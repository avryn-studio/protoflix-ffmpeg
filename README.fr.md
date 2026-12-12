# FFmpeg de ProtoFlix

Une version de FFmpeg améliorée pour ProtoFlix : une version officielle figée, plus un petit jeu de modifications à nous. Ce dossier en garde les sources. Les règles sont dans l'ADR 0041 : FFmpeg est livré dans chaque version de ProtoFlix, et mis à jour et défait avec le serveur.

## Contenu

- `build.sh` : construit FFmpeg 9.1 (depuis le 2026-11-28 ; avant, la tête de `release/9.0`, commit 76c070a, depuis le 2026-11-27, 9.0.2 depuis le 2026-11-13, 8.1.3 avant), dont l'archive est vérifiée par son empreinte (et sa signature pour une version publiée), avec nos filtres, nos correctifs, et chromaprint, dav1d 1.5.5 (1.5.4 jusqu'au 2026-11-27) et x264 (branche stable de 2025) construits en statique (dépendances dans l'en-tête). La version s'annonce `9.1-protoflix`.
- `components.sh` : les seules parties de FFmpeg construites (étape I). Ce sont celles que le serveur demande, et celles qui lisent ce qu'une bibliothèque de films, de séries et de musique contient.
- `bundle.sh` : fait de cette construction le dossier livré dans les versions de ProtoFlix, avec ses bibliothèques à côté, sauf celles qui restent au système (glibc, libstdc++, libva, libdrm, zlib, expat). `deploy/package/ffmpeg.sh` l'appelle sur Debian 12, avec un cache.
- `filters/vf_tonemap_protoflix.c` et son modèle : le filtre `tonemap_protoflix`. Il convertit du HDR10 (PQ, BT.2020, 4:2:0 en 10 bits, planaire ou P010) en BT.709 8 bits, en une passe, avec la courbe de la table de tons de ProtoFlix.
- `patches/0001` : enregistre le filtre dans FFmpeg.
- `patches/0002` : `tonemap_vaapi` accepte un film HDR10 sans métadonnées de mastering. Il le mappe comme un écran BT.2020 de 1000 nits, au lieu de le refuser.
- `patches/0003` à `0014` : la puce du Pixel 6 (Google Tensor, gs101), repris de Pixel Server (correctifs de 2026-10-12, sauf celui de Vulkan). Ils corrigent les codecs V4L2 du MFC (10 bits, pas des lignes, horodatages, fin de flux, métadonnées HDR10), et ajoutent le filtre `scale_g2d` (taille et HDR10 vers SDR par le G2D) et le décodeur AV1 `av1_bigocean`. Ils se construisent sur tout Linux et ne servent que là où est la puce.
- `patches/0015` : après un saut précis (`-ss` avant `-i`), les images que rien ne référence, avant le point demandé, sont écartées avant le décodeur (étape G, « Les sauts »). La lecture des unités NAL est à part, dans `fftools/protoflix_preroll.h`, pour le fuzzing.
- `patches/0016` (retiré le 2026-11-28) : FFmpeg 9.0 décalait d'un segment le départ d'une playlist HLS de type EVENT lue depuis son début. FFmpeg 9.1 a la correction.
- `patches/0045` : repris de FFmpeg master (`e689cc63f`) : l'IDCT HEVC 16×16 et 32×32 x86 saute les colonnes nulles, environ −2 % sur le décodage HEVC (V2, lot 1).
- `fuzz/` : le fuzzing de notre code sous AddressSanitizer (étape I).
- `watch.sh` : la veille des versions de FFmpeg, dav1d, x264 et des bibliothèques jointes.
- `bench/bench.sh` : le banc de mesure de `PLAN.md`.

**Côté serveur :** au démarrage, ProtoFlix essaie le filtre sur quelques images. S'il est là, tout HDR10 converti sur le processeur passe par lui (`Hardware.ToneFilter`), avec le pic du film quand il est connu. Sinon, la table ou la chaîne de filtres servent de repli. La suite de tests du moteur passe avec notre FFmpeg, avec le 7.1 de Debian 13 et avec le 5.1 de Debian 12.

**Distribution :** dans le `.deb`, l'archive et l'image Docker de chaque version (ADR 0041), construit une fois par architecture sur Debian 12.

```sh
ffmpeg -i film.mkv -vf "zscale=w=1920:h=-2:f=bicubic,tonemap_protoflix" ...
```

Options :
- `peak` : pic du film en nits. Par défaut, il est lu dans l'image, ou vaut 1000.
- `simd=0` : n'utilise que le code générique, pour comparer.

## Mesures, 2026-11-09

Serveur OVH : Xeon E-2386G, 4 cœurs, protection « Downfall » active. Les essais tournent dans le chroot Debian 13 de l'utilisateur d'essai. Extraits de films 4K HDR10.

**Qualité face à la table de tons, même image, 6 scènes de 2 films :** SSIM de 0,9992 à 0,9996, PSNR de 60 à 63 dB. La table elle-même s'écarte de la chaîne exacte de 49 à 52 dB : le filtre est plus près de la courbe qu'elle.

**Chaîne complète, 30 s de 4K HDR vers 1080p, x264 veryfast à 8 Mb/s, 4 cœurs, 3 passes :**

| Extrait | Table (ProtoFlix avant) | `tonemapx` de Jellyfin | **`tonemap_protoflix`** |
|---|---|---|---|
| Forrest Gump | 15 s | 10,73 à 10,85 s | **10,58 à 10,65 s** |
| Interstellar | — | 10,13 à 10,22 s | **10,06 à 10,15 s** |

**Filtre seul, 240 images 1080p, étape par étape :**

| Version | 1 cœur | 4 cœurs |
|---|---|---|
| Table (zscale, lut3d en flottants) | — | 2,5 s |
| Vecteurs, lectures groupées AVX2 (*gather*) | 3,6 s | 1,15 s |
| Vecteurs, lectures simples | 2,6 s | 0,86 s |
| Valeurs lues mises en registre directement | 2,44 s | 0,92 s |
| `min` et `max` natifs | 2,15 s | 0,76 s |
| Octets de sortie compactés par `packus` | 1,96 s | 0,70 s |
| **Multiplications-additions fusionnées (FMA), table PQ de 32 Ko** | **1,75 s** | **0,62 s** |
| `tonemapx` de Jellyfin, pour comparer | 1,58 s | 0,60 s |

La version générique, sans AVX2, est passée de 6,4 à 1,7 s sur 4 cœurs.

**Ce qui n'a rien donné, ou a ralenti :**
- **Les lectures groupées d'AVX2** sont plus lentes que des lectures simples quand le microcode contre Downfall (Gather Data Sampling) est chargé, ce qui est le cas de la plupart des Intel de 6e à 11e génération. Sur un processeur non touché (AMD, Intel N100, 12e génération et après), elles pourraient redevenir plus rapides : c'est à essayer.
- **Calculer le gamma** au lieu de le lire, par logarithme et exponentielle ou par polynôme sur la mantisse : au mieux aussi rapide. Le polynôme reste dans la version AVX2, faute de mieux.
- **Faire passer les valeurs ou les indices par la mémoire.**
- **Une table pour le facteur de tons** au lieu d'une division.
- **Les approximations de l'inverse et de la racine.**

**Le profilage a trouvé trois vraies causes :**
- valeurs écrites une à une puis relues en vecteur, qui bloquait la transmission entre écriture et lecture (93 % du temps) ;
- bornes compilées en comparaisons et mélanges ;
- `-ffp-contract=off` de FFmpeg, qui interdisait les FMA.

## Plan, étapes 1 et 2 (2026-11-09)

Mesuré avec `bench/bench.sh`, la marge de qualité étant fixée par `PLAN.md`.

**Étape 1, décodage.** On saute le déblocage du décodeur HEVC sur certaines images. Qualité face au décodage complet, avant encodage, 3 scènes par film :

| Réglage | Forrest Gump | Interstellar | Heart (SDR) | Chaîne Forrest Gump |
|---|---|---|---|---|
| Décodage complet | — | — | — | 10,55 à 10,60 s |
| **`noref`, retenu** | 0,9995 à 0,9998 | 0,99995 à 0,99998 | 0,9994 à 0,9998 | 10,26 à 10,59 s (−1 à −3 %) ; Heart −3 % |
| `bidir` | 0,9982 à 0,9985 | 0,9988 à 0,9997 | **0,99796** (refusé) | 10,05 à 10,14 s (−5 %) |
| `all` | **0,988** à 0,995 (refusé) | — | — | 9,61 à 9,67 s (−9 %) |

Le nombre de fils du décodeur réglé par défaut est le bon : 8 fils ne gagnent que 1 %, dans le bruit de mesure ; 2 fils perdent 7 %.

**Étape 2, réduction fusionnée : abandonnée.** Même une réduction quasi gratuite (`fast_bilinear`, de mauvaise qualité) ne fait gagner aucune milliseconde à la chaîne, de 10,24 à 10,26 s comme avec zscale : la réduction tourne en parallèle des vrais goulets.

**Où va le temps, chaîne complète Forrest Gump, 39 s de processeur en tout :** décodage HEVC 4K ≈ 54 %, x264 ≈ 33 %, réduction et tons ≈ 13 %. Sans carte graphique, il reste peu à gagner : le décodeur de FFmpeg est déjà en assembleur, et x264 est réglé au plus rapide sans perte visible. Les gains suivants sont du côté de l'iGPU (étape 4), de la compilation (étape 5) et de la couverture du filtre (HLG, Dolby Vision).

## Étape 4, iGPU (2026-11-09)

- **Le défaut de l'encodeur Intel**, qui échouait ou bloquait sur une image mappée de taille non multiple de 16, ne se produit plus avec FFmpeg 8.1 et le pilote iHD 25.2 (Debian 13) : extraits entiers passés à 802 et à 1080 lignes. Le détour par une taille alignée reste dans le serveur pour les FFmpeg et pilotes plus anciens.
- **Les tons sur la carte sans métadonnées de mastering** (correctif 0002) : un HDR10 sans métadonnées passe maintenant, mappé comme un écran de 1000 nits. Le serveur le détecte au démarrage, sur un flux sans métadonnées : avec notre FFmpeg, `ToneMapNeedsMastering` devient faux et tous les HDR10 passent par la carte ; avec celui de Debian 13, il reste vrai.

## De bout en bout : ProtoFlix avec son FFmpeg, face à Jellyfin et Emby (2026-11-09)

Serveur OVH (Debian 12), paquet `protoflix-ffmpeg` 8.1.3 pour Debian 12 installé ; le serveur le prend tout seul. Même banc que `docs/testing/benchmarks/ovh-protoflix-jellyfin-emby.md` : 4 cœurs, client H.264 1080p. « Total » = de la demande aux 30 premières secondes servies.

**Avec l'iGPU (Emby n'y a pas droit) :**

| Extrait | Total PF · JF | 1er segment PF · JF | Sauts PF · JF |
|---|---|---|---|
| 1080p H.264 | **0,60** · 1,19 s | **0,12** · 0,59 s | **0,14–0,15** · 0,40–0,54 s |
| 4K SDR | **5,14** · 5,27 s | **2,11** · 2,57 s | **0,42–0,47** · 1,06–1,31 s |
| 4K HDR (Interstellar) | **5,86** · 6,04 s | **0,62** · 1,27 s | **0,63–0,98** · 1,96–2,10 s |
| 4K HDR (Forrest Gump) | **4,32** · 4,55 s | **0,46** · 1,07 s | **0,69–0,88** · 1,84–1,91 s |

**Processeur seul :**

| Extrait | Total PF · JF · Emby | 1er segment PF · JF | Sauts PF · JF |
|---|---|---|---|
| 1080p H.264 | **0,54** · 1,20 · 4,30 s | **0,12** · 0,60 s | **0,14–0,15** · 0,40–0,55 s |
| 4K SDR | **11,2** · 12,3 s · (11,1 s la veille) | **1,12** · 2,66 s | **1,63–1,73** · 3,58–3,88 s |
| 4K HDR (Interstellar) | 10,9 · (10,5 s la veille) · — | **1,17** · (2,48 s) | **1,22–1,82** · (2,75–3,44 s) |
| 4K HDR (Forrest Gump) | **9,6** · 10,2 · *7,4* s | **1,01** · 2,31 s | **1,64–2,02** · 2,95–3,67 s |

- **ProtoFlix est devant au total partout, sauf Interstellar sur le processeur**, où il est à 4 % derrière. Le démarrage et les sauts sont deux fois plus rapides. Sur le processeur, la conversion des 4K HDR passe de 15–19 s (FFmpeg de Debian, table) à 8,6–9,7 s.
- **En débit établi seul, sans le démarrage, Jellyfin reste 9 à 20 % devant sur le processeur en HDR, et environ 10 % sur l'iGPU.** Il encode en CRF 23, soit environ 3,8 Mb/s en SDR, contre 8 Mb/s pour ProtoFlix. Il travaille donc moins, pour une image moins fidèle : SSIM de 0,945, contre 0,986 pour ProtoFlix, mesuré le même jour (`docs/testing/benchmarks/ovh-protoflix-jellyfin-emby.md`).
- *Emby en italique : pas de mappage des tons HDR.*
- **Passes écartées :** quelques passes de Jellyfin et d'Emby ont pris 3 à 10 fois plus de processeur que d'habitude (Interstellar et Heart, de 46 à 128 s). La même chose est arrivée plus tôt à ProtoFlix et à Jellyfin. Le serveur, qui fait aussi tourner la production de Klarvi, en est probablement la cause (fréquence ou charge) ; la valeur de la veille est donnée entre parenthèses.
- **Défaut trouvé en chemin :** `strip --strip-unneeded`, dans le script de paquet, rendait le décodage dix fois plus lent (corrigé).

## FFmpeg intégré aux versions, sur l'iGPU (2026-11-10)

C'est le FFmpeg livré dans chaque version (ADR 0041, `bundle.sh`) : construit sur Debian 12, avec 23 bibliothèques jointes, mais la libva et le pilote iHD de la machine. Essayé sur le serveur OVH (Debian 12, noyau 6.1, iHD 23.1, UHD 750) face au paquet `protoflix-ffmpeg` construit pour Debian 12. Rien n'a été installé : le dossier est resté chez l'utilisateur d'essai.

- **Détection du serveur** (suite du moteur, `TestVAAPIChainOnARealDevice`) : la carte décode, mappe les tons, et n'a pas besoin des métadonnées de mastering, grâce au correctif 0002. Toute la suite du moteur passe.
- **iGPU, 30 s de 4K HDR10 (Forrest Gump) vers 1080p,** décodage, tons et encodage sur la carte : 4,67 à 4,79 s pour le FFmpeg intégré, contre 4,46 à 4,84 s pour le paquet. L'image est identique (SSIM 1,000). En SDR (Heart), 3,87 à 3,93 s contre 3,75 à 3,94 s.
- **Processeur, 10 s de la même 4K HDR10,** `tonemap_protoflix` et x264, 4 cœurs, 5 passes alternées : 4,42 à 4,44 s pour les deux, et le même temps processeur (16,3 s).
- **À part :** le pilote i915 de ce serveur écrit des avertissements sur la mise en veille de l'affichage, qui n'a pas d'écran (`DC state mismatch`). Il en écrivait déjà 413 avec l'ancien paquet : ce n'est pas FFmpeg, et l'encodage n'en souffre pas. Certaines passes ont été 3 à 10 fois plus lentes, pour les deux FFmpeg, comme déjà vu sur ce serveur ; elles sont écartées.

## Dans l'image Docker, sur l'iGPU (2026-11-10)

L'image (`deploy/docker/Dockerfile`) a été essayée sur OVH, avec la carte passée au conteneur (`/dev/dri`, groupe `render`). Docker 20.10 de Debian 12 y a été installé le temps de l'essai, sans toucher au pare-feu, puis retiré.

- **Le pilote Intel doit être `non-free`,** en Debian 12 comme en 13 : la version libre n'encode qu'à qualité fixe (CQP) et refuse le débit cible du serveur, si bien qu'il ne voyait pas la carte. Avec `non-free`, la détection trouve le décodage et les tons sur la carte, sans besoin des métadonnées de mastering (16 s, comme sur l'hôte).
- **Au calme, le conteneur va aussi vite que l'hôte,** en Debian 12 comme en 13 : 30 s de 4K HDR10 en 4,8 s sur la carte, et AAC à 0,16 s pour 10 s de son. L'image reste donc en Debian 13, dont les pilotes connaissent les cartes Intel récentes.
- **Fausse piste, corrigée :** une première série semblait montrer Debian 13 jusqu'à 60 fois plus lent sous Docker (AAC à 11,7 s). En réalité, la suite de tests du moteur tournait en même temps dans d'autres conteneurs. Ils se partagent un même groupe de contrôle (`system.slice`), alors que les essais en chroot passaient par la session SSH (`user.slice`) et gardaient leur part de processeur.

**Les fils d'x264 sur un processeur Intel à deux fils par cœur.** Sur le Xeon E-2386G (6 cœurs, 12 fils), 10 s de 4K HDR vers 1080p prennent :
- 3,6 à 3,9 s avec 6 fils x264, autant que de cœurs ;
- 9 à 17 s avec 9 à 12 fils ;
- 13 à 16 s avec le réglage automatique d'x264, qui en prend 18.

Le temps part dans `x264_8_trellis_coefn`, et ce n'est pas l'AVX-512 : l'interdire ne change rien. L'AMD Ryzen 7 5700G du poste de développement ne connaît pas cet effondrement. Le serveur borne déjà x264 à la moitié des processeurs logiques, 8 au plus (`encodeThreads`, 6 ici) : il n'en a jamais souffert. Seules des commandes FFmpeg lancées à la main sans `-threads` en souffraient, et elles avaient faussé plusieurs mesures « lentes » de ce serveur.

## Étape A : point de départ de la qualité (2026-11-10)

Banc `bench/quality.sh`. Chaque logiciel convertit avec son propre FFmpeg et ses propres arguments, relevés dans son code ou ses journaux, 10 s par scène, vers 1080p. Mesure : VMAF (`vmaf_v0.6.1`) et SSIM, avec un FFmpeg de banc construit par `bench/build-vmaf.sh`, jamais livré.
- **Encodage** : la sortie face à l'image du même logiciel juste avant l'encodage. Cela juge l'encodeur et ses réglages, quelle que soit la courbe de tons.
- **5 % pires** : moyenne des 5 % d'images les plus mauvaises, ce qu'un spectateur remarque.
- Sur les scènes SDR, le total face à la source réduite par spline36 donne les mêmes écarts.

| Scène | Jellyfin : débit, VMAF moyen / 5 % pires | Emby | ProtoFlix (réglage actuel) | ProtoFlix au débit de Jellyfin |
|---|---|---|---|---|
| Forrest Gump, clair (HDR) | 1,6 Mb/s : 94,8 / 86,4 | 1,2 : 92,0 / 84,3 | 4,5 : 98,2 / 92,1 | 1,7 : 95,0 / **79,7** |
| Forrest Gump, peau (HDR) | 1,7 : 90,4 / 87,4 | 1,3 : 88,1 / 85,2 | 4,2 : 95,8 / 93,8 | 1,6 : 90,2 / **83,2** |
| Interstellar, sombre (HDR) | 1,4 : 93,4 / 90,6 | 1,1 : 91,7 / 89,1 | 3,7 : 97,0 / 93,9 | 1,5 : 93,5 / **87,6** |
| Interstellar, aplats (HDR) | 0,9 : 91,0 / 89,0 | 0,7 : 89,8 / 87,5 | 3,5 : 94,9 / 93,2 | 0,9 : 90,8 / **83,3** |
| Heart, eau sombre (SDR) | 1,8 : 90,0 / 84,7 | 1,8 : 87,6 / 81,7 | 8,3 : 96,5 / 94,0 | 2,0 : 89,9 / **82,6** |
| Heart, feu (SDR) | 3,2 : 95,0 / 86,1 | 3,3 : 94,0 / 85,4 | 8,3 : 99,1 / 94,3 | 3,2 : 94,5 / **85,1** |
| Heart, détail (SDR) | 4,3 : 85,4 / 77,9 | 4,1 : 81,9 / 73,4 | 8,2 : 91,5 / 83,2 | 4,4 : 85,3 / **72,0** |

**Ce que ça dit :**
- **Avec ses réglages actuels, ProtoFlix a la meilleure image partout,** mais en dépensant 2 à 4 fois plus de débit que Jellyfin.
- **À débit égal, il fait jeu égal en moyenne, mais ses 5 % pires images perdent 1 à 6 points de VMAF.** Son débit moyen fixe répartit mal les bits : les images difficiles en manquent. Jellyfin, en qualité constante plafonnée (CRF 23), les protège. C'est l'objet de l'étape D.
- **Emby est derrière partout,** et ne mappe pas les tons HDR.
- **À l'œil,** sur l'image du milieu de chaque scène, les écarts sont faibles : ils se concentrent dans les pires images.

**Relevé en chemin :** `-skip_loop_filter noref`, retenu à l'étape 1 du premier plan, n'a jamais été branché dans le serveur.

**Pas encore mesuré :** le son. ViSQOL sera construit depuis ses sources officielles au début de l'étape E.

## Étape D : le réglage d'x264 (2026-11-10)

Banc `bench/ratecontrol.sh`, mêmes 7 scènes, VMAF face à l'image avant encodage. Chaque CRF est comparé au débit moyen fixe réglé sur le débit exact que ce CRF a produit : deux façons de dépenser les mêmes bits.

**À bits égaux, le CRF plafonné gagne sur les pires images** (VMAF moyen / 5 % pires) :

| Scène | CRF 22 plafonné | Débit moyen fixe, même débit |
|---|---|---|
| Forrest, clair, 1,6 Mb/s | 95,1 / 87,4 | 95,3 / 80,6 |
| Forrest, peau, 1,7 | 91,2 / 88,2 | 90,4 / 83,5 |
| Interstellar, sombre, 1,5 | 93,9 / 91,6 | 94,0 / 89,1 |
| Interstellar, aplats, 1,0 | 91,9 / 90,1 | 91,0 / 84,5 |
| Heart, eau sombre, 2,2 | 91,4 / 86,9 | 91,2 / 85,9 |
| Heart, feu, 3,6 | 96,3 / 87,9 | 96,0 / 87,3 |
| Heart, détail, 5,0 | 87,5 / 80,5 | 86,9 / 75,0 |

**Choix du CRF, sous le plafond actuel** (le débit que le serveur donne au client), face au réglage d'avant :
- **CRF 15** ne perd nulle part au-delà du bruit (0,3 point au pire) et gagne jusqu'à 2,4 points sur les pires images, à débit quasi égal.
- **CRF 16** économise 20 % sur certaines scènes, mais perd jusqu'à 0,8 point sur leurs pires images.
- **CRF 18** perd jusqu'à 1,7 point en moyenne. Écarté.

**Réglages fins au CRF 15 :**
- **`subme=4`** gagne sur toutes les scènes, jusqu'à 0,9 point en moyenne et 2,4 sur les pires images. Le `subme=1` d'avant avait été choisi au seul SSIM. Il coûte environ un tiers de plus à x264, soit à peu près 15 % de la conversion (mesuré sur le Ryzen, 4 cœurs bridés).
- **`aq-mode=3`** est mitigé : la moyenne monte un peu, les pires images baissent sur trois scènes (−0,7 sous l'eau), avec plus de débit. Non retenu.

**Retenu, dans le serveur (`codecArgs`) :** `-crf 15 -maxrate D -bufsize 2D`, `subme=4`. Face au réglage d'avant :

| Scène | Avant : VMAF moyen / 5 % pires | Après |
|---|---|---|
| Forrest, clair | 98,2 / 92,3 | 98,4 / 94,3 |
| Forrest, peau | 95,8 / 93,8 | 96,8 / 95,3 |
| Interstellar, sombre | 97,0 / 94,2 | 97,4 / 95,9 |
| Interstellar, aplats | 94,8 / 93,1 | 95,4 / 94,6 |
| Heart, eau sombre | 96,4 / 94,0 | 96,6 / 94,2, à 7,9 Mb/s au lieu de 8,3 |
| Heart, feu | 99,1 / 94,4 | 99,1 / 94,4 |
| Heart, détail | 91,5 / 83,2 | 92,8 / 85,7 |

Les encodeurs matériels (iGPU, Nvidia, Pixel) gardent leur réglage pour l'instant, et les copies hors ligne aussi : elles visent une taille de fichier. Les deux sont à mesurer à part.

**Le serveur OVH n'est pas fiable pour la vitesse.** Il traverse des phases où tout tourne 5 à 8 fois plus lentement, à fréquence normale : 0,32 instruction par cycle au lieu de 2 à 3, et 88 % des cycles à attendre la mémoire, pour peu de défauts de cache. L'iGPU dort pendant ce temps. Le serveur ne charge pas le pilote qui compterait les erreurs de mémoire (EDAC). Les mesures de qualité n'en dépendent pas ; celles de vitesse se font ailleurs, ou en alternance stricte.

### À distance : la taille de l'image sous une limite de débit (2026-11-11)

Banc `bench/distance.sh`, mêmes 7 scènes, x264 réglé comme le serveur (CRF 15 plafonné, `subme=4`). Pour chaque limite du client, chaque taille est encodée avec tout le budget (90 % de la limite), ramenée en 1080p comme le ferait le lecteur, puis notée au VMAF face à la même image 1080p avant encodage. Moyenne des 7 scènes, VMAF moyen / 5 % pires :

| Limite | 1080p | 720p | 540p | 480p | 360p | Choix d'avant |
|---|---|---|---|---|---|---|
| 6 Mb/s | **96,2 / 92,8** | 93,5 / 89,4 | 89,3 / 84,5 | 87,1 / 81,8 | 78,3 / 71,7 | 720p |
| 4 Mb/s | **94,8 / 90,2** | 92,9 / 88,2 | 89,1 / 84,2 | 87,0 / 81,8 | 78,3 / 71,7 | 720p |
| 3 Mb/s | **93,3 / 87,5** | 92,0 / 87,0 | 88,6 / 83,2 | 86,8 / 81,2 | 78,3 / 71,7 | 480p |
| 2 Mb/s | 90,1 / 82,1 | **89,9 / 83,6** | 87,3 / 81,4 | 85,5 / 79,3 | 78,1 / 71,6 | 480p |
| 1,5 Mb/s | 86,7 / 76,4 | **87,5 / 79,7** | 85,8 / 78,9 | 84,1 / 77,3 | 77,4 / 70,1 | 360p |

- **La règle d'avant réduisait l'image bien trop tôt.** Elle demandait 80 % du débit nominal de chaque taille, alors que le CRF plafonné tire bien mieux parti d'un petit budget. À 3 Mb/s, elle donnait du 480p, 6 points sous le 1080p en moyenne, et jusqu'à 11 points de moins sur certaines scènes (Forrest, peau). À 1,5 Mb/s, elle donnait du 360p, 10 points sous le 720p.
- **Nouvelle règle** (`heightForBudget`) : 1080p dès 2,7 Mb/s de budget (limite de 3 Mb/s), 720p dès 1,3 Mb/s, puis 480p et 360p par extrapolation, ces débits n'étant pas mesurés. 1440p et 2160p ne changent pas.
- **Entre 2 et 3 Mb/s**, le 720p garde mieux les scènes difficiles (feu, détail : 3 à 7 points de plus sur les pires images), alors que le 1080p ne gagne que 0,2 point en moyenne. Le 720p est donc choisi.
- **`ref=3` et `me=umh`** ne changent rien, à 0,1 point près. Non retenus.
- Le débit donné à l'image est tout le budget, x264 n'en prenant que ce qu'il lui faut. Une image 1080p coûte environ 1,5 fois plus de calcul que du 720p ; `MaxHeight` borne toujours ce que la machine tient.

## Étape E : le son (2026-11-10)

Extraits de 15 s, 5.1 à 48 kHz, décodés sans perte :
- Interstellar (DTS-HD MA, sans perte) : dialogue en salle de réunion, et couloir avec ambiance ;
- Heart (E-AC-3) : feu, puis scène sous l'eau avec musique et ambiance ;
- Forrest Gump (AAC) : dialogue dans le bus.

**Passage de 5.1 à stéréo** (`bench/downmix.sh`), mesuré selon EBU R128. « Voix » est l'écart entre le canal central, passé seul dans le même mélange, et tous les autres canaux.

| Extrait | Lo/Ro standard : intensité, voix, crête | Voix +3 dB |
|---|---|---|
| Forrest, bus | −29,8 LUFS, +24,5 LU, −18,4 dBTP | −26,8, +27,5, −15,4 |
| Heart, eau | −26,3, −5,9, −8,7 | −25,6, −2,9, −7,1 |
| Heart, feu | −24,4, −13,6, −9,9 | −24,3, −10,6, −7,4 |
| Interstellar, couloir | −29,2, +2,4, −11,5 | −27,2, +5,4, −8,6 |
| Interstellar, dialogue | −34,8, +10,8, −18,4 | −31,7, +13,8, −15,4 |

- **Erreur corrigée le jour même :** le banc mesurait d'abord le `-ac 2` de FFmpeg écrit en FLAC, donc en nombres entiers. FFmpeg baisse alors tout le mélange de 7,7 dB pour ne jamais écrêter : les canaux avant passent à 0,41, le centre et les arrières à 0,29. Mais vers l'AAC, qui reçoit des nombres flottants, il garde les niveaux standard. Le serveur était donc déjà au bon niveau : −30,1 LUFS sur un vrai film du Pixel, avant comme après.
- **Ce qui change vraiment :** le passage se fait explicitement aux niveaux Lo/Ro (ITU-R BS.775), suivi d'un limiteur à −1 dBFS qui compense son propre délai. Avant, rien n'empêchait une somme de dépasser le niveau maximal, que le lecteur aurait écrêtée. Ce n'est le cas d'aucun des extraits mesurés, dont les crêtes restent de 4 à 18 dB en dessous.
- **Seulement quand la source a plus de canaux que la sortie** (`Downmix` de la décision) : une source stéréo n'est pas touchée.
- **Voix +3 dB** fait ressortir les dialogues de 3 LU. C'est un choix de confort, devenu une option du compte le 2026-11-11 : « Voix renforcée », dans la page Compte du web (`voice_boost` des préférences). Le serveur met alors le centre à 1,0 au lieu de 0,707 (`center_mix_level=1`), avec le même limiteur. Elle ne vaut que pour un passage en stéréo : vers une sortie 5.1, le centre garde son canal. Un client qui ne connaît pas l'option ne l'efface pas en renvoyant ses préférences.

**Codecs** (`bench/audio.sh`, ViSQOL en mode audio, sur le mélange Lo/Ro, gauche et droite notées à part puis moyennées ; MOS-LQO, environ 4,7 au mieux) :

| Extrait | AAC `fast` 192 (avant) | AAC `twoloop` 192 | `twoloop` 160 | `twoloop` 128 | Opus 128 | Opus 96 |
|---|---|---|---|---|---|---|
| Forrest, bus | 4,686 | 4,681 | 4,663 | 4,633 | 4,704 | 4,677 |
| Heart, eau | 4,626 | 4,635 | 4,577 | 4,484 | 4,648 | 4,580 |
| Heart, feu | 4,542 | **4,626** | 4,551 | 4,378 | 4,624 | 4,573 |
| Interstellar, couloir | 4,662 | 4,661 | 4,622 | 4,578 | 4,647 | 4,598 |
| Interstellar, dialogue | 4,702 | 4,679 | 4,662 | 4,602 | 4,635 | 4,619 |

- **`twoloop` (le codeur par défaut de FFmpeg) est retenu à 192 kb/s.** Il gagne nettement sur la scène la plus chargée, et fait jeu égal ailleurs. Mesuré au niveau Lo/Ro, celui que reçoit vraiment l'encodeur. Sur le même son baissé de 7,7 dB, `fast` faisait illusion. `twoloop` coûte deux fois plus de calcul, mais 15 s de son passent en 0,5 s sur un cœur.
- **Opus n'apporte rien** face à l'AAC `twoloop` à 192 kb/s, et perd sur le dialogue d'Interstellar. Non retenu.
- **Baisser le débit de l'AAC** coûte vite : à 128 kb/s, jusqu'à −0,25.

## Le filtre de tons, plus vite que `tonemapx` partout (2026-11-11)

Banc `bench/tons.sh` : le filtre seul, sur 120 images 1080p HDR10 gardées brutes en mémoire, avec le temps de lecture retiré. `tonemapx` reçoit les réglages que Jellyfin lui donne. Médiane de 5 à 7 passes alternées.

**Ce qui a payé :**
- **Le gamma d'un bloc d'un seul tenant.** Un diagnostic qui le supprimait divisait le temps par deux. Calculé à la fin du travail de chaque pixel, il attendait le reste ; et avec les 16 registres de l'AVX2, le compilateur débordait sur la pile. Le bloc calcule désormais d'abord la lumière linéaire de ses 32 pixels, puis ses 12 gammas, indépendants les uns des autres. **−26 % en AVX2.**
- **Une version AVX-512** : 16 voies et 32 registres, choisie à l'exécution. Option `avx512=0` pour comparer.
- **Un gamma moins cher** : un polynôme de degré 3 au lieu de 4 (erreur maximale 8,5e-5, soit 0,022 niveau en 8 bits), et l'exposant découpé en flottants au lieu de deux multiplications entières (10 cycles chacune sur Intel).

**Ce qui n'a rien donné :** le gamma lu dans une table (−3 %) ; les indices de table passés par la mémoire au lieu d'extractions (+1 %).

**Image :** AVX2 et AVX-512 donnent la même image au bit près, sur 1920×1080, 1918×1078, 1000×562 et 34×18, en entrée planaire comme en P010. Face à l'ancienne version, le PSNR est de 78,4 dB et 0,09 % des octets diffèrent d'un niveau (le nouveau polynôme). La version générique reste à 72,5 dB de l'AVX2.

| Machine | Extrait, cœurs | Avant | **Maintenant** | `tonemapx` |
|---|---|---|---|---|
| Xeon E-2386G (OVH), AVX2 | Interstellar, 1 | 1186 ms | **863 ms** | 1053 ms |
| | Interstellar, 4 | 351 ms | **268 ms** | 320 ms |
| Xeon E-2386G, AVX-512 | Interstellar, 1 | — | **699 ms** | 1053 ms |
| | Interstellar, 4 | — | **215 ms** | 320 ms |
| Ryzen 7 5700G (PC), AVX2 | Forrest, 1 | 939 ms | **660 ms** | 1003 ms |
| | Forrest, 4 | 371 ms | **248 ms** | 387 ms |
| | Interstellar, 1 | 1485 ms | **893 ms** | 1282 ms |
| | Interstellar, 4 | 392 ms | **250 ms** | 385 ms |

Sur l'Intel, ProtoFlix était derrière `tonemapx` de 8 à 17 %. Il est maintenant devant de 16 à 18 % en AVX2, et de 33 à 34 % en AVX-512. Sur l'AMD, il est devant de 30 à 36 %. Le serveur OVH n'étant pas fiable pour la vitesse, ces mesures sont faites en alternance stricte et au calme.

## Étape B : le HDR gardé vers un écran HDR (2026-11-11)

Avant, un film HDR qu'il fallait convertir, par exemple pour tenir le débit d'une connexion, perdait toujours son HDR, même vers une télé HDR. Maintenant, quand le client a déclaré un écran HDR10 et le HEVC Main 10, le serveur lui envoie du **HEVC Main 10 en HDR10** au lieu d'une image mappée en SDR.

**La chaîne**, sur la carte de bout en bout : `scale_vaapi=…:format=p010`, puis `hevc_vaapi -profile:v main10 -tag:v hvc1`. Rien n'est mappé. Les images gardent leurs repères de couleur (BT.2020, PQ) et leurs métadonnées de mastering et de niveau lumineux, que l'encodeur réécrit dans le flux. Le décodage, la réduction et l'encodage restent sur la carte.

**Contrôles :**
- **Les métadonnées arrivent.** Sur Forrest et Interstellar, le flux produit porte BT.2020, PQ, le mastering display et MaxCLL/MaxFALL de la source, à l'identique. Le test sur l'iGPU les cherche dans les segments HLS eux-mêmes.
- **La détection au démarrage** fait passer un flux HDR10 de x265 par la chaîne exacte de lecture, puis vérifie avec `showinfo` que la sortie dit encore tout cela. Sinon la capacité n'est pas annoncée.
- **L'image ne bouge pas.** Elle est mesurée face à la source réduite en 10 bits par zscale, dans le même signal PQ (presque uniforme pour l'œil) :

| Extrait (20 s) | Débit | PSNR Y | SSIM | Écart de luminance moyen | Vitesse |
|---|---|---|---|---|---|
| Forrest, 4K → 1920×802 | 8 Mb/s | 46,4 dB | 0,9953 | 0,13 / 1023 | 1,9× |
| | 12 Mb/s | 46,6 dB | 0,9960 | 0,13 / 1023 | 2,3× |
| Interstellar, 4K → 1080p | 8 Mb/s | 48,0 dB | 0,9972 | 0,09 / 1023 | 1,7× |
| | 12 Mb/s | 48,1 dB | 0,9974 | 0,09 / 1023 | 1,7× |

Aucune dérive de couleur ou de lumière, et un écart dû à la seule compression. Le HEVC gagne peu de 8 à 12 Mb/s : le débit qu'il reçoit, celui d'un encodeur matériel H.264, est généreux. Le baisser relève de l'étape C.

**Quand ce n'est pas fait :**
- Écran SDR, client sans HEVC 10 bits (Chrome, Firefox), HLG, Dolby Vision profil 5 : les tons sont mappés comme avant.
- Sous-titre image incrusté, ou désentrelacement : l'image doit passer en mémoire, donc les tons sont mappés comme avant.
- Si la carte échoue au lancement, le repli sur le processeur mappe les tons, au lieu d'envoyer en H.264 une image HDR délavée.
- Le Dolby Vision sur base HDR10 part comme cette base.

**Pas encore :** le Pixel n'a pas cette chaîne (Nvidia l'a depuis le 2026-11-23, voir le portable hybride). Le HDR n'est pas non plus gardé sur le processeur seul, car x265 est trop lent en direct. Reste aussi à regarder le résultat sur la télé de référence.

## Étape C : le HEVC de la carte au lieu de son H.264 (2026-11-11)

Banc `bench/hevc.sh` sur l'UHD 750. Chaque scène est faite comme le serveur la fait sur la carte (décodée, réduite en 1080p, tons HDR mappés sur la carte), puis gardée sans perte. Les deux encodeurs partent de cette même image et sont notés au VMAF contre elle : seuls l'encodeur et le débit changent. 12 Mb/s est le débit que le serveur donne à un encodeur matériel en 1080p.

| Scène | H.264 12 Mb/s | **HEVC 12 Mb/s** | HEVC 8 Mb/s | H.264 8 Mb/s |
|---|---|---|---|---|
| Forrest, clair | 99,19 / 96,51 | **99,41 / 97,45** | 99,29 / 96,94 | 99,01 / 95,96 |
| Forrest, peau | 98,73 / 97,33 | **98,98 / 97,80** | 98,65 / 97,35 | 98,33 / 96,85 |
| Interstellar, sombre | 99,10 / 96,93 | **99,25 / 97,49** | 99,09 / 97,08 | 98,80 / 96,23 |
| Interstellar, aplats | 97,09 / 96,06 | **97,33 / 96,22** | 97,08 / 95,97 | 96,65 / 95,33 |
| Heart, eau sombre | 98,07 / 95,22 | **98,40 / 96,06** | 98,04 / 95,52 | 97,44 / 94,30 |
| Heart, feu | 99,56 / 95,88 | **99,70 / 97,28** | 99,61 / 96,73 | 99,40 / 94,96 |
| Heart, détail | 96,02 / 91,94 | **97,64 / 95,44** | 95,85 / 91,99 | 93,47 / 87,97 |

VMAF moyen / moyenne des 5 % pires images. La scène de Tulsa, presque noire, n'est pas retenue.

- **À débit égal**, le HEVC gagne sur chaque scène : de 0,14 à 1,62 point en moyenne, et jusqu'à 3,5 points sur les pires images (Heart, détail).
- **Avec un tiers de débit en moins** (8 contre 12 Mb/s), il égale le H.264 : au pire 0,17 point de moins en moyenne, sous le seuil de 0,5 point des règles du plan, et autant ou mieux sur les pires images.

**Retenu :**
- Le serveur garde son débit et sort du HEVC vers les clients qui le lisent (télé Android, mobile, Safari), pour une meilleure image.
- Sur une connexion limitée, le HEVC n'a plus la pénalité d'un tiers que reçoit l'encodeur matériel H.264 pour choisir la taille de l'image : à 4 Mb/s, l'image reste plus grande.
- Chrome et Firefox gardent le H.264, car leur profil n'a pas le HEVC.
- Le repli sur le processeur reste en H.264 (x264).
- La carte doit avoir fait et relu du HEVC au démarrage (`EncodesHEVC`).

## Étape C sur le Pixel : le HEVC de la puce (2026-11-14)

La puce du Pixel 6 (MFC) encode aussi le HEVC Main en 8 bits. Elle n'encode pas le Main 10 par `hevc_v4l2m2m` : le HDR ne peut donc pas être gardé sur le Pixel par cette voie.

**La méthode, banc `bench/hevc-pixel.sh` :**
- Les 8 scènes de `hevc.sh` sont faites sur la carte d'OVH comme le serveur les fait, puis gardées presque sans perte (x264, CRF 4) pour voyager.
- Le Pixel les encode avec les arguments du serveur (`gs101Codec`), en H.264 et en HEVC, à 12, 8, 6 et 4 Mb/s.
- Elles sont notées au VMAF sur OVH, contre le fichier que la puce a reçu.

**Différence HEVC moins H.264, au même débit :**

| Scène | 12 Mb/s | 8 Mb/s | 6 Mb/s | 4 Mb/s |
|---|---|---|---|---|
| Forrest, clair | +0,50 / +1,42 | +0,61 / +1,89 | +0,70 / +2,22 | +0,89 / +2,76 |
| Forrest, peau | +1,15 / +1,54 | +1,58 / +1,69 | +1,93 / +2,30 | +2,53 / +1,82 |
| Interstellar, sombre | +0,86 / +2,08 | +1,11 / +2,61 | +1,30 / +2,43 | +2,05 / +5,53 |
| Interstellar, aplats | +1,78 / +1,96 | +1,60 / +2,09 | +1,64 / +2,25 | +1,81 / +2,80 |
| Heart, eau sombre | −0,41 / −1,88 | −0,18 / −1,28 | +0,78 / −0,32 | +1,45 / +4,13 |
| Heart, feu | −0,11 / −0,62 | −0,08 / −0,49 | +0,03 / +1,08 | +1,10 / +5,34 |
| Heart, détail | −0,35 / −0,71 | +0,23 / −0,01 | +0,88 / +0,71 | +2,41 / +3,48 |
| Tulsa | +0,83 / +0,96 | +1,21 / +1,54 | +1,32 / +1,72 | +1,38 / +1,94 |

Écart de VMAF moyen / écart sur la moyenne des 5 % pires images. À 12 Mb/s, le H.264 de la puce fait de 94,9 (Heart, détail) à 99,5 de moyenne.

**Ce que ça dit :**
- **À 6 Mb/s et moins,** le HEVC de la puce gagne partout, jusqu'à 5,5 points sur les pires images. Il ne perd qu'une fois, 0,32 point sur les pires images de Heart, eau sombre, à 6 Mb/s.
- **À 8 et 12 Mb/s,** il recule sur le grain de Heart, jusqu'à 1,9 point sur les pires images. Ce n'est pas le cas du HEVC de l'iGPU.
- **Il ne rattrape pas la part de débit en plus** donnée à l'encodeur matériel : le HEVC à 4 Mb/s reste derrière le H.264 à 6 Mb/s sur Heart.

**Retenu :**
- **Sans limite de débit,** le Pixel garde son H.264 à 12 Mb/s en 1080p.
- **Quand le flux est tenu à 6 Mb/s ou moins** (une limite du client, comme une connexion à distance, ou une source de peu de débit), il sort du HEVC vers les clients qui le lisent. C'est le cas où la conversion sert le plus.
- **La pénalité de taille d'image** de l'encodeur matériel reste, en HEVC aussi.
- **Le serveur l'apprend au démarrage** : la puce doit avoir fait et relu du HEVC (`HEVCMaxBitrate` à 6 Mb/s pour le Pixel, sans limite pour l'iGPU).
- **Essayé sur le Pixel :** des segments HLS en fMP4, étiquette `hvc1`, chacun lisible seul avec l'en-tête.

**Relevé en chemin :** la scène de Tulsa de `hevc.sh` partait à 300 s, la fin du film. Elle ne gardait que 7 images, d'où « presque noire ». Elle part maintenant à 120 s.

## Étape F : le HLG dans `tonemap_protoflix` (2026-11-11)

Avant, un film HLG passait par la chaîne de filtres (zscale, tonemap, zscale), et seul le HDR10 profitait du filtre de ProtoFlix. Le filtre lit maintenant le HLG aussi, comme BT.2100 le prévoit pour un écran de 1000 nits :
1. l'inverse de l'OETF HLG, canal par canal, donne la lumière de la scène ;
2. l'OOTF (gamma système 1,2) multiplie les trois canaux par la luminance de la scène à la puissance 0,2 ;
3. le reste est celui du PQ : primaires BT.709, Hable, gamma.

Les deux transformations sont lues dans des tables. Le choix suit chaque image (`trc=auto`), ou l'option `trc=hlg`, que le serveur donne explicitement : un FFmpeg plus ancien refuse cette option, au lieu de prendre l'image pour du PQ.

Banc `bench/hlg.sh` : extraits HLG faits depuis les films HDR10 (conversion exacte en flottants), filtre face à la chaîne actuelle, 5 s en 1080p.

| Extrait | PSNR Y / U / V | SSIM | Luminance moyenne, écart | Filtre, 1 cœur | Chaîne, 1 cœur |
|---|---|---|---|---|---|
| Forrest | 59,8 / 49,0 / 51,3 dB | 0,9989 | +0,03 | 654 ms | 2528 ms |
| Interstellar | 56,4 / 46,7 / 47,8 dB | 0,9987 | +0,13 | 874 ms | 3392 ms |
| Interstellar, aplats | 56,5 / 48,2 / 46,1 dB | 0,9986 | +0,13 | 900 ms | 3391 ms |

- **Même image que la chaîne**, à l'œil comme aux mesures. L'interprétation du HLG par zimg (OOTF comprise) est donc la même.
- **3,8 fois plus vite** sur un cœur.
- **Le PQ ne bouge pas.** Le travail des lignes est construit deux fois, une pour le PQ et une pour le HLG, et le choix se fait une fois par ligne. Une première version testait le HLG dans la boucle : elle coûtait 3,5 % au PQ, et AVX2 et AVX-512 n'étaient plus identiques au bit près. Maintenant, le PQ sort au bit près comme avant et à la même vitesse (691 ms contre 694 ms, 218 contre 226 ms sur 4 cœurs). AVX2 et AVX-512 restent identiques au bit près, en PQ comme en HLG ; la version générique reste à 2 niveaux près.
- **Le serveur** détecte au démarrage si le filtre lit le HLG (`ToneFilterHLG`), puis l'utilise pour le HLG mappé sur le processeur. Sinon, il garde la chaîne.

## Étape F : le pic de chaque scène, mesuré à la volée (2026-11-11)

Jusqu'ici, le blanc de l'image SDR était fixé au pic annoncé par le film (souvent 1000 nits) pour tout le film. Une scène qui ne monte qu'à 200 ou 300 nits sortait donc sombre et terne : c'est la plainte la plus courante sur les conversions HDR vers SDR.

**Option `dynamic=1` de `tonemap_protoflix`, en PQ :**
- **Mesure :** à chaque image, sur un pixel sur seize, le 99,9e centile de la plus forte composante R'G'B'. Un petit reflet ne fixe pas le blanc.
- **Lissage :** en log2 sur 20 images (environ une seconde). À un changement de plan net, quand la moyenne de l'image saute, le pic est pris tel quel.
- **Bornes :** jamais au-dessus du pic annoncé par le film. Jamais au-dessous de `min_peak`, 300 nits par défaut, pour qu'une nuit reste une nuit.

**La référence : libplacebo**, le moteur de rendu de mpv, avec sa propre détection du pic et la même courbe Hable (`bench/peak.sh`, et libplacebo par le FFmpeg de Jellyfin en Vulkan sur l'UHD 750). Le plancher a été choisi face à elle. PSNR Y de nos images face aux siennes, sur 10 s par scène :

| Scène | Pic fixe | Plancher 203 nits | **300 nits** | 400 nits | 500 nits |
|---|---|---|---|---|---|
| Forrest, clair | 24,3 dB | 27,9 | **45,8** | 34,9 | 30,0 |
| Forrest, peau | 24,6 | 32,9 | **41,2** | 32,2 | 29,1 |
| Forrest, fin | 23,8 | 32,7 | **38,3** | 30,9 | 28,0 |
| Interstellar, sombre | 27,6 | 28,5 | **30,3** | 31,4 | 31,4 |
| Interstellar, aplats | 31,1 | 33,2 | **39,3** | 43,4 | 39,2 |
| Interstellar, fin | 30,2 | 28,4 | **29,7** | 34,9 | 38,5 |
| Moyenne | 26,9 | 30,6 | **37,4** | 34,6 | 32,6 |

Avec le pic fixe, notre image est 24 à 31 dB loin de libplacebo, nettement plus sombre (luminance moyenne 10 à 15 % sous la sienne). Avec le pic mesuré et un plancher de 300 nits, elle la rejoint : 37,4 dB en moyenne, jusqu'à 45,8.

**Sur 20 s par scène** (`bench/peak.sh`, pic fixe → pic mesuré) :

| Scène | Pic utilisé (min / médiane / max) | Plus grand saut d'une image à l'autre | Luminance moyenne | Pixels au blanc | Temps, 1 cœur |
|---|---|---|---|---|---|
| Forrest, clair | 300 / 300 / 300 | 0 % | 86,5 → 101,1 | 0 → 0 % | 1967 → 2167 ms |
| Forrest, peau | 300 / 300 / 300 | 0 % | 64,4 → 74,4 | 0 → 0 % | 1961 → 2146 ms |
| Forrest, fin | 300 / 300 / 300 | 0 % | 64,4 → 74,4 | 0 → 0 % | 1971 → 2186 ms |
| Interstellar, sombre | 300 / 300 / 377 | 4,4 % | 59,3 → 68,8 | 0 → 0,06 % | 2613 → 2902 ms |
| Interstellar, aplats | 300 / 300 / 300 | 0 % | 44,9 → 51,6 | 0 → 0 % | 2612 → 2865 ms |
| Interstellar, fin | 300 / 300 / 391 | 6,8 % | 77,2 → 90,5 | 0 → 0,02 % | 2656 → 2881 ms |

- **Ces masters montent rarement au-dessus de 300 nits.** Le pic mesuré reste donc souvent au plancher. Le gain vient surtout de là : le blanc ne se règle plus sur un pic de 1000 nits que le film n'atteint presque jamais.
- **Le pic change sans à-coup**, de 7 % au plus d'une image à l'autre. Aucune respiration n'est visible.
- **Les hautes lumières tiennent** : au plus 0,06 % des pixels partent au blanc.
- **Coût : environ 10 % du filtre.** La mesure se fait sur un seul fil, avant le travail en parallèle. Ça reste bien moins qu'une conversion.
- **Le serveur** détecte au démarrage un filtre qui sait le faire (`ToneFilterDynamic`, même construction que le HLG). Il s'en sert pour le HDR10 mappé sur le processeur, avec le pic du film comme plafond. Le HLG, scène et écran de référence fixés par la norme, et les tons faits par la carte (VAAPI, Pixel) restent comme avant.

## Étape F : le Dolby Vision profil 5 (2026-11-11)

Un film en profil 5 n'a pas d'image BT.2020 : son signal IPT n'a ses vraies couleurs qu'une fois remis en forme par les données RPU de chaque image. Sans elles, il sort vert et violet. Le serveur refusait donc de le convertir (`hdr_tonemap_unavailable`), et il ne se lisait que sur un appareil Dolby Vision.

**`tonemap_protoflix` le remet en forme comme libplacebo** (le moteur de mpv) lit les données de FFmpeg. Pour chaque image :
1. **Les pivots et les coefficients** sont lus du RPU (pivots sur 2^bl_bit_depth, coefficients sur 2^coef_log2_denom).
2. **Chaque composante** prend le morceau de courbe où tombe l'échantillon : un polynôme, ou un MMR, qui combine les trois composantes et leurs produits jusqu'au troisième ordre.
3. **Les matrices :** la matrice du RPU donne L'M'S', le PQ donne la lumière linéaire, puis la matrice LMS → BT.2020 (celle de libplacebo, multipliée par celle du RPU).
4. **La suite** est celle du PQ. Le pic est celui de la source annoncée par le RPU ; avec `dynamic=1`, c'est le pic de chaque image (niveau 1 du RPU), lissé comme en PQ.

La remise en forme est vectorisée : chaque morceau de courbe est calculé pour toutes les voies, et chaque voie garde le sien. C'est 2,5 fois plus rapide qu'un calcul voie par voie, avec la même image au bit près.

**Échantillon :** « Mystery Box Dolby Vision Profile 5 », cité par le wiki de Kodi : 4K à 60 i/s, 99 s, profil 5 niveau 9, source annoncée à 1001 nits. `bench/dovi.sh`.

**Le décodage, seul :** libplacebo décode le profil 5 en PQ BT.2020, sans mappage des tons ; notre chemin PQ, déjà validé, le mappe ; puis on le compare à notre chemin profil 5, au même pic.

| Moment | PSNR Y / U / V | SSIM | Luminance moyenne, nous / libplacebo |
|---|---|---|---|
| 5 s | 49,1 / 46,2 / 46,0 dB | 0,9944 | 136,4 / 136,7 |
| 30 s | 31,0 / 40,2 / 40,0 dB | 0,9812 | 64,5 / 64,7 |
| 60 s | 42,2 / 52,3 / 50,0 dB | 0,9951 | 54,3 / 54,3 |
| 85 s | 52,1 / 50,8 / 50,5 dB | 0,9966 | 116,6 / 116,7 |

- **Même décodage que libplacebo :** la luminance moyenne est à 0,3 niveau près, et à l'œil les images sont identiques.
- **À 30 s, l'écart est plus grand.** De la fumée rouge et jaune très saturée y sort de ce que le BT.709 peut afficher, et chacun l'écrête à sa façon.
- **Face au rendu complet de libplacebo** (sa propre courbe Hable), notre image est environ 5 % plus claire, le même écart qu'en HDR10, qui tient à la normalisation de la courbe et pas au Dolby Vision.
- **Le chemin réel du serveur marche :** le RPU survit à la réduction par zscale et par scale, et au décodage par VAAPI, qui donne la même image au bit près que le décodage logiciel. Réduit par la carte, l'écart est celui d'un autre algorithme de réduction (39 dB en luminance).
- **Coût :** 5,4 s de filtre pour 10 s de 1080p60 sur un cœur, 1,6 fois le chemin PQ (3,3 s).
- **Rien ne bouge ailleurs :** PQ (pic fixe et pic mesuré, AVX2, AVX-512, version générique) et HLG sortent au bit près comme avant.

**Le serveur** sait au démarrage que son filtre fait le profil 5 : aucune image de test ne porte de RPU, donc il le lit dans l'aide du filtre (`ToneFilterDoVi`). Un film en profil 5 est alors converti par ce filtre, même s'il est marqué PQ, avec `trc=dovi`. Sans ce filtre, il reste refusé. Le test `TestDolbyVision5ThroughTheEngine` fait passer le vrai film par le moteur quand `PROTOFLIX_DV5_SAMPLE` le désigne.

## Étape H : arm64, le Pixel compris (2026-11-11)

**Construction croisée** au lieu de l'émulation : `CROSS=aarch64-linux-gnu` dans `build.sh` et `bundle.sh` prend le compilateur arm64 de Debian 12 et les bibliothèques `-dev:arm64` (multiarch). Sur 4 cœurs d'OVH, la construction prend une dizaine de minutes, là où l'émulation prenait plus d'une heure. `bundle.sh` trouve les bibliothèques par les en-têtes ELF (`readelf`), puisque le programme ne tourne pas sur la machine qui construit. `deploy/package/ffmpeg.sh` fait de même dans un conteneur amd64. Le dossier arm64 pèse 55 Mo.

**Sur le Pixel 6, à côté de ProtoFlix, sans le toucher :**
- `scale_g2d`, `tonemap_protoflix`, les codecs V4L2 du MFC et `av1_bigocean` sont là ;
- les trois essais de démarrage du serveur pour la puce passent : G2D, HEVC encodé puis décodé, tons HDR10 sur le G2D ;
- un vrai film 4K HDR10 (HEVC 10 bits), 30 s converties en 1080p SDR par la chaîne du serveur (décodage MFC, `scale_g2d` avec `tonemap=bt2390`, `h264_v4l2m2m` à 8 Mb/s), **donne le même fichier au bit près** qu'avec le FFmpeg de Pixel Server ;
- le temps est le même : 7,6 s contre 8,1 s, puis 8,4 s, pour 30 s de film. Un essai à 20,8 s tombait pendant le début d'une lecture sur la TV, et n'est pas retenu.

**Le Pixel y est passé le 2026-11-11 à 22:46** (`/opt/protoflix-test/ffmpeg`, pour le serveur et pour le service média). Au démarrage, le serveur reconnaît la puce comme avant (`gs101`, tons sur le G2D, décodage), et en plus notre filtre de tons avec le HLG, le pic de chaque scène et le Dolby Vision 5. Le HDR10 reste converti par le G2D. Le filtre de tons sert à ce que le G2D ne sait pas faire.

**Le filtre de tons sur les cœurs ARM** (code générique, sans NEON) : 30 s d'un film 4K HDR10, décodé par le MFC, réduit en 1080p P010 par le G2D, puis converti par `tonemap_protoflix`, prennent 19,1 s, soit 1,6 fois le temps réel ; 20,1 s avec le pic mesuré. Le G2D seul prend 7,6 s. Un flux Dolby Vision 5 ou HLG passe donc, ce que le Pixel ne savait pas faire avant ; plusieurs à la fois demanderont la version NEON.

## Étape H : le filtre de tons sur ARM (2026-11-12)

**Le code générique était huit fois plus lent sur ARM que sur x86** : 21 images 1080p par seconde sur un Cortex-X1 à 2,8 GHz, le gros cœur du Pixel 6, contre environ 180 sur un cœur x86. Ses vecteurs de huit flottants prennent deux registres NEON chacun, et le travail d'un bloc ne tenait plus dans les 32 registres : 6 000 accès à la pile dans la fonction des lignes.

**Trois changements :**
- **Une version NEON à quatre voies,** un registre par vecteur, choisie au démarrage sur ARM. La gamma y est calculée comme en AVX2, sans la table de 256 Ko : les douze puissances de 2^(1/12) tiennent dans trois registres, et une recherche d'octets (`tbl`) les choisit.
- **Le P010 lu en vecteurs** (décalages, chrominance séparée par permutation), pour toutes les versions. Le P010 est ce que donnent le G2D du Pixel et les cartes.
- **Six tranches par fil au lieu d'une,** distribuées à mesure que les fils se libèrent, et la mesure du pic de chaque scène découpée elle aussi, avec un histogramme par tranche additionné ensuite. Sur un processeur à gros et petits cœurs (le Pixel 6 en a 2 X1, 2 A76 et 4 A55), chaque image attendait la tranche d'un petit cœur, 3,5 fois plus lent.

**Sur le Pixel 6**, 300 images 1080p, un gros cœur :

| Entrée | Avant | NEON |
|---|---|---|
| 10 bits planaire | 13,8 s | 8,6 s |
| P010 | 15,6 s | 8,8 s |

**La chaîne du serveur,** 30 s de film 4K HDR10 (décodage MFC, G2D vers 1080p P010, filtre de tons, encodeur MFC) :
- pic fixe : 18,9 s avant, **12 à 13 s** après ;
- pic de chaque scène : 20,4 s avant, **13,4 à 14,7 s** après ;
- G2D seul, pour comparer : 7,7 s.

Les écarts entre essais viennent de la chauffe du téléphone. Un film HLG ou Dolby Vision 5 passe donc à plus de deux fois le temps réel.

**L'image :** NEON s'écarte du code générique de 62 à 74 dB de PSNR (la gamma calculée au lieu de la table, comme en AVX2), en PQ comme en HLG. Le P010 et le 10 bits planaire donnent la même image au bit près. Sur x86 (OVH), l'image ne change pas au bit près, en AVX2 comme en AVX-512 et pic de chaque scène compris. Le P010 y gagne 10 % en AVX-512, et la mesure découpée 12 % sur 4 fils.

## Étape G : le démarrage et les sauts (2026-11-12)

**Où passe le temps** (`bench/startup.sh`, chaîne du serveur, jusqu'au premier segment HLS de 2 s) :
- **Au début du film :**
  - sur OVH, conversion logicielle d'un 4K HDR : 1,2 à 1,4 s ;
  - sur le Pixel, par la puce : 0,65 s, ou 1,0 s avec notre filtre de tons ;
  - une copie sans conversion : 0,1 à 0,4 s.
- **Réduire l'analyse de l'entrée** (`-probesize`, `-analyzeduration`) ne change rien. **Réduire l'anticipation d'x264** (`rc-lookahead`) gagne 5 % : pas retenu, pour une perte de qualité possible.
- **Après un saut, c'est plus long :** 1,4 s au lieu de 0,65 s sur le Pixel. Le démultiplexeur part de l'image-clé d'avant, et toutes les images jusqu'au point demandé sont décodées puis jetées. Les vrais films ont une image-clé toutes les 2 à 10 s, parfois 30 s.

**Le correctif 0015** écarte, pendant ce rattrapage, les images qu'aucune autre ne référence (H.264 : `nal_ref_idc` nul ; HEVC : images non référencées de la plus haute sous-couche, selon le `hvcC`). Il agit dans le démultiplexeur de `ffmpeg`, avant le décodeur, donc aussi pour les décodeurs matériels qui ne lisent pas les en-têtes de tranche (V4L2, la puce du Pixel). L'option `-skip_frame noref` de FFmpeg ne vaut que pour ses décodeurs logiciels.

**L'image ne change pas :** les images après le saut sont identiques au bit près, son compris. C'est vérifié sur 48 images après 10 sauts dans 3 films, en HEVC et en H.264, par le logiciel sur OVH et par la puce du Pixel, ainsi que sur des segments HLS entiers.

**Mesures :**

| | Avant | Après |
|---|---|---|
| Pixel, Interstellar, saut à 30 min, puce + G2D, 1er segment | 1,73 s | 1,25 s |
| Pixel, Interstellar, saut à 50 min, idem | 2,39 s | 1,47 s |
| Pixel, idem avec notre filtre de tons | 1,89 et 2,67 s | 1,48 et 1,77 s |
| OVH, logiciel, 48 images après un saut (Interstellar, Forrest) | 1,4 à 3,0 s | 1,2 à 2,3 s |

- **Images décodées :** de 30 à 55 % de moins en HEVC, de 15 à 20 % en H.264.
- **Sans effet sur certains films :** *The Odyssey* marque toutes ses images comme références (`TRAIL_R`), même celles que rien ne référence. Rien n'y est écarté, et le saut reste à 1,4 s.
- **Pas touché :** les copies sans conversion, qui sautent déjà à l'image-clé (`-noaccurate_seek`), et la lecture d'un film en cours de téléchargement (ADR 0048), qui saute après l'entrée.

**Dans l'interface web, sur le Pixel** (2026-11-13). Interstellar est converti par la puce et lu dans le navigateur. On mesure du clic sur la barre de lecture jusqu'à la reprise de l'image, aller-retour vers le serveur compris, deux sauts à chaque position, en alternant les deux FFmpeg :

| Saut vers | FFmpeg d'avant | Avec le correctif |
|---|---|---|
| 30 min | 2,15 et 2,18 s | 1,72 et 1,68 s |
| 50 min | 2,80 et 2,91 s | 1,84, 1,90 et 1,91 s |
| 1 h 30 | 1,46 s | 1,39 et 1,38 s |

Jusqu'à une seconde de moins, là où l'image-clé est loin du point demandé.

## Étape G, la fin : bibliothèques, lectures groupées, iGPU (2026-11-12)

**dav1d et x264 construits par nous,** en statique, au lieu de ceux de Debian 12 (dav1d 1.0.0, x264 de 2022) :
- **dav1d 1.5.4** (1.5.5 depuis le 2026-11-27), vérifié par la somme publiée avec la version ;
- **x264, branche stable du 2025-06-08** (`b35605ac`) : x264 ne publie pas de versions, la somme est celle de l'archive de code.videolan.org.

Le dossier livré n'a plus `libdav1d` ni `libx264` à côté, et leurs sources partent avec celles de FFmpeg. Il grossit de 5 Mo en amd64 (80 Mo), 2 Mo en arm64 (57 Mo), car x264 y est en 8 et 10 bits.

| Mesure | Avant (Debian 12) | Après |
|---|---|---|
| AV1 4K 10 bits, 10 s, OVH, 1 fil | 1,96 s | 1,84 s |
| AV1 4K, Pixel, 2 gros cœurs | 3,25 s | 3,17 s |
| AV1 1080p, Pixel, 1 gros cœur | 1,67 s | 1,56 s |
| x264, 15 s de 1080p, Pixel, 2 gros cœurs | 24,7 s | 24,5 s |

- **Images identiques** au bit près pour dav1d. Pour x264, même VMAF à 0,02 point près, et la même taille à 0,4 % près.
- **Le gain de vitesse est faible :** 3 à 7 % pour dav1d, à peine 1 % pour x264. Sur OVH, les temps d'x264 n'ont pas pu être pris : un autre projet tournait sur les mêmes cœurs.
- **L'intérêt est ailleurs :** des versions choisies et suivies par nous, avec leurs corrections, sans attendre Debian. Ce suivi devient notre travail (étape I).
- **x265 reste celui de Debian :** il ne sert qu'à fabriquer l'échantillon HDR10 de l'essai de démarrage de l'iGPU.

**Les lectures groupées** (option `gather` du filtre, `-1` par défaut : choix automatique) :

| | Valeur par valeur | Lectures groupées |
|---|---|---|
| Xeon E-2386G, AVX-512, protection Downfall active | 1,19 s | 1,12 s |
| Xeon E-2386G, AVX2 | 1,44 s | 1,98 s |
| Ryzen 7 5700G (non touché par Downfall), AVX2, meilleur de 6 essais | 6,5 s | 7,3 s |

Elles sont donc prises en AVX-512, et laissées en AVX2. La même image dans tous les cas. Le Ryzen a été mesuré dans un conteneur limité à un cœur, sur le poste de développement : les temps y varient beaucoup, c'est le meilleur essai qui compte.

**L'encodage basse consommation de l'iGPU** (`low_power`) n'est pas retenu :
- **Sur l'UHD 750 d'OVH,** il n'accepte qu'une qualité constante, sans contrôle du débit. Ce contrôle demande le micrologiciel HuC, que le noyau de Debian 12 ne charge pas sur cette génération. L'activer, c'est changer un paramètre du noyau et redémarrer, ce qui n'est pas fait sur ce serveur.
- **Là où cet encodeur est le seul** (Intel N100 et puces récentes), FFmpeg le prend déjà de lui-même : rien à forcer.

## Étape I : seulement ce que ProtoFlix utilise (2026-11-13)

**Le recensement.** Le code du serveur a été parcouru pour lister tout ce qu'il demande à FFmpeg : encodeurs, formats de sortie, filtres, protocoles. Aucun argument ne vient de l'utilisateur ni d'un module, seul le chemin du programme se règle. Pour lire, on garde :
- les conteneurs de la liste que le serveur impose déjà aux FFmpeg anciens (`platform/mediaexec/input.go`) ;
- les codecs que ces conteneurs portent, anciens compris (AVI, RealMedia, WMV, sous-titres en image).

`components.sh` tient ces listes. `build.sh` part de `--disable-everything` et s'arrête si un nom ne correspond à rien.

| | Avant | Après |
|---|---|---|
| Décodeurs | 524 | 192 |
| Démultiplexeurs (formats lus) | 358 | 80 |
| Encodeurs | 197 | 27 |
| Formats écrits | 183 | 24 |
| Filtres | 489 | 67 |
| Protocoles | 29 | 8 |
| Périphériques | 8 | 1 (`lavfi`, les images de test) |
| Dossier livré, amd64 | 80 Mo | 57 Mo |
| Dossier livré, arm64 | 57 Mo | 35 Mo |

- **Gardés tels quels :** les analyseurs, les filtres de flux et les décodeurs matériels, petits et insérés par FFmpeg lui-même.
- **Protocoles :** `file`, `pipe`, `fd` pour les fichiers ; `http`, `tcp`, `udp`, `rtp` et `crypto` pour la TV en direct. Partis : FTP, RTMP, MMS, Gopher, Icecast, `tee`, `concat`, `data`…
- **Bibliothèques retirées :** libass, FreeType, Fontconfig, WebP et Opus. Elles ne servaient qu'à des filtres de texte et à des encodeurs que le serveur n'utilise pas. FFmpeg lit lui-même le WebP et l'Opus. Avec elles partent les bibliothèques qu'elles tiraient : HarfBuzz, FriBidi, GLib, PCRE2, PNG, Brotli, Graphite. Il en reste 7 à côté du programme au lieu de 21.

**Les contrôles :**
- **Les suites de tests du moteur** (transcodage, ffprobe, catalogue, espace privé) passent sur OVH avec la version réduite, iGPU compris. Les tests sautés sont les mêmes qu'avec la version complète. Le test Dolby Vision 5 passe aussi sur un vrai film.
- **Toute la bibliothèque du Pixel**, soit 172 fichiers de films, séries, musique et pochettes, est lue par les deux versions. Les flux annoncés et le nombre d'images décodées sur les 5 premières secondes de chaque flux, sous-titres compris, sont identiques.
- **La chaîne de la puce du Pixel** (G2D, tons, encodeur MFC) donne le même fichier au bit près sur un vrai film, son compris.

**Deux manques relevés au passage**, qui existaient déjà avec la version complète :
- **Pas de TLS :** une chaîne de TV en `https` ne peut pas être lue par notre FFmpeg. Il faudrait OpenSSL ou GnuTLS, ou que le serveur lise lui-même le flux et le passe à FFmpeg. Corrigé le 2026-11-14 (« La TV en `https` »).
- **Pas de Nvidia :** nvenc, NVDEC et `scale_cuda` ne sont pas construits, faute des en-têtes `nv-codec-headers`. Une machine Nvidia convertit sur le processeur. Construits depuis le 2026-11-14 (« Nvidia »).

## Étape I : fuzzing et veille (2026-11-13)

**Le fuzzing de notre code**, avec un FFmpeg construit avec `--toolchain=gcc-asan` (AddressSanitizer). Il tourne dans le chroot d'OVH, `/proc` monté le temps des essais :
- **`fuzz/tone.sh`, le filtre de tons :** 2 112 essais, tous passés par le filtre, **aucune erreur mémoire**.
  - 16 tailles d'image, de 1×1 à 1921×803, dont des impaires et des lignes d'un pixel.
  - Des échantillons aléatoires, tous nuls ou tous au maximum, en P010 et en planaire.
  - Les modes PQ, HLG et pic de chaque scène ; le code générique, AVX2, AVX-512, avec et sans lectures groupées ; sur 1 et 4 fils.

  Un premier passage s'était dit propre à tort : la version réduite n'a pas les générateurs d'images employés, et aucun essai n'atteignait le filtre. Le script compte désormais les essais réussis, et affiche les échecs qui ne sont pas des erreurs mémoire.
- **`fuzz/dovi.sh`, les métadonnées Dolby Vision :** 12 images d'un vrai film profil 5, dont des octets ont été changés au hasard, 400 fois, passées par le filtre en mode Dolby Vision. 394 copies ont fait passer au moins une image, 4 549 images en tout : **aucune erreur mémoire**. Ce que l'analyseur RPU de FFmpeg laisse passer arrive à `dovi_map()`, qui borne le nombre de morceaux et les ordres.
- **`fuzz/preroll_fuzz.c`, la lecture des paquets du correctif 0015 :** 20 millions d'entrées, des octets au hasard ou des paquets presque bien formés aux longueurs fausses, chaque tampon alloué à sa taille exacte. Sous AddressSanitizer et UndefinedBehaviorSanitizer : **aucune erreur**. 1,3 % des paquets sont jugés écartables : le chemin qui écarte est bien parcouru, et pas seulement les refus.

Le correctif 0015 a été réécrit pour sortir cette lecture dans `fftools/protoflix_preroll.h`. Avec cette nouvelle écriture, les images après un saut restent les mêmes au bit près (3 films, 9 sauts), et les tests du moteur passent.

**La veille, `watch.sh`.** Elle signale, et sort en code 1 si quelque chose est plus récent :
- une version corrective de FFmpeg dans la même branche, ou une nouvelle branche ;
- une nouvelle version de dav1d ;
- de nouveaux commits sur la branche stable d'x264 ;
- une version plus récente dans Debian 12 des bibliothèques jointes (`BUNDLED.txt`), mises à jour de sécurité comprises.

Le 2026-11-13, elle signale **FFmpeg 9.0.2, une nouvelle branche**. Rien d'autre : les bibliothèques jointes sont à jour. En la faisant tourner, un défaut de `bundle.sh` est apparu : sur une machine multiarch, chaque version était écrite deux fois dans `BUNDLED.txt`. Le nom du paquet garde maintenant son architecture.

## Passage à FFmpeg 9 (2026-11-13)

La base passe de FFmpeg 8.1.3 à **9.0.2**, vérifiée par sa somme et par la signature de FFmpeg. La branche 9.0 a eu deux versions correctives, la condition de l'ADR 0041 pour en changer. La 9.0 ne retire aucune option du programme `ffmpeg` dont le serveur se sert. Le numéro de libavformat change (62 vers 63), sans effet pour nous : nos programmes sont liés en statique.

**Le report des correctifs :**
- **13 des 15 s'appliquent tels quels,** et le filtre de tons se compile sans changement.
- **Deux ont été recalés,** sans changer leur code :
  - le 0004, parce qu'une ligne d'inclusion a bougé dans `v4l2_buffers.c` ;
  - le 0012, parce que la liste des données annexes d'image s'est allongée. Notre type dma-buf se place après le nouveau dernier.
- **Un correctif de plus, le 0016,** pour un défaut que la suite du moteur a trouvé, décrit plus bas.

**Le défaut trouvé : le départ des playlists EVENT.** FFmpeg 9.0 a changé la lecture des playlists HLS de type EVENT, celles qu'écrit le serveur. Il retire du premier horodatage la durée des segments déjà passés, pour placer le départ au début de la liste. Mais il les compte au moment où il lit le premier paquet, et la lecture a souvent déjà ouvert le segment suivant. Une playlist lue depuis son début partait donc à −2 s, une durée de segment, et `ffmpeg` décalait toute l'image d'autant.
- **Ce qui l'a montré :** l'incrustation des sous-titres en image (PGS, VobSub), dont le test relit la sortie HLS du serveur avec FFmpeg pour chercher la boîte rouge à 3 s et à 21 s. Il ne la trouvait plus. L'incrustation elle-même était juste : c'est la relecture qui était décalée.
- **Le serveur** ne relit jamais ses propres playlists. Mais la TV en direct lit celles des fournisseurs, et une chaîne en EVENT aurait eu le même décalage.
- **La correction (0016) :** le décompte part du segment d'où vient vraiment le premier paquet. C'est la même idée que le correctif de FFmpeg, publié après la 9.0 (`f6fa0d3fda`) mais absent de sa branche 9.0. Le 0016 sera retiré quand la base l'aura.

**Les contrôles :**
- **Les suites de tests du moteur** passent sur OVH (transcodage, ffprobe, catalogue, espace privé : 150 réussis), avec les mêmes tests sautés qu'en 8.1.3.
  - Le test Dolby Vision 5 sur un vrai film dépassait son délai : le serveur traversait une de ses phases lentes, 10 à 19 s pour décoder 5 s de 4K, et 8.1.3 échouait de la même façon. Sa commande, passée à la main sans délai, donne ce que le test attend (H.264 1280×720, BT.709). Les images remises en forme sont identiques au bit près entre 8.1.3 et 9.0.2, sur 48 images.
- **Sur le Pixel**, la version arm64 est essayée à côté de celle installée, sans la remplacer :
  - **la puce :** G2D, codecs du MFC et tons du G2D répondent ;
  - **les deux chaînes du serveur** (G2D seul, et G2D avec notre filtre de tons) donnent **une vidéo identique au bit près**, sur 30 s d'un film 4K HDR10 ;
  - **les images après un saut** sont identiques, sur 4 sauts dans *The Odyssey* et 4 dans Interstellar, où le correctif 0015 agit ;
  - **toute la bibliothèque, 174 fichiers,** est lue à l'identique : flux annoncés, et images décodées sur les 5 premières secondes de chaque flux ;
  - **les vitesses ne changent pas :** temps avant le premier segment (copie, G2D, filtre, au début et à 30 min), filtre de tons seul, décodage HEVC logiciel. Les écarts restent sous ceux d'une mesure à l'autre.
- **Le son :** le passage en stéréo est identique au bit près. L'encodeur AAC de FFmpeg 9 donne de légères différences, sans perte de qualité. Mesuré avec ViSQOL (étape E), en `twoloop` à 192 kb/s, le réglage du serveur :

| Extrait | 8.1.3 | 9.0.2 |
|---|---|---|
| Forrest, bus | 4,681 | 4,681 |
| Heart, eau | 4,635 | 4,629 |
| Heart, feu | 4,626 | 4,620 |
| Interstellar, couloir | 4,661 | 4,663 |
| Interstellar, dialogue | 4,679 | 4,681 |

  8.1.3 retrouve exactement les notes de l'étape E. Les écarts de 9.0.2, 0,006 au plus, restent bien sous celui qui sépare 192 de 160 kb/s (0,02 à 0,08) : du bruit.
- **Les tailles** ne changent pas : 57 Mo pour amd64, 35 Mo pour arm64.
- **Le fuzzing du filtre de tons** (`fuzz/tone.sh`) est refait sous AddressSanitizer avec FFmpeg 9 : 2 112 essais, tous passés par le filtre, **aucune erreur mémoire**.

## La TV en `https` (2026-11-14)

Jusqu'ici, notre FFmpeg n'avait aucune bibliothèque TLS : une chaîne en `https` échouait (« Protocol not found »), alors que le serveur la lui passait bien.

**Le choix de l'utilisateur : OpenSSL du système.**
- **Pourquoi celle-là :** `libssl.so.3` est présente sur tous les Linux visés (Debian 12 et 13, Ubuntu 22.04 et après, Fedora…). Elle reste au système, comme libva : aucun fichier de plus à côté du programme, et ses correctifs de sécurité arrivent avec ceux de la distribution.
- **La licence :** FFmpeg n'accepte OpenSSL 3 qu'avec `--enable-version3`. Le FFmpeg livré passe donc de la GPL version 2 ou plus à la **GPL version 3**. ProtoFlix le lance comme un programme à part : sa licence à lui ne change pas.
- **Écartés :**
  - **GnuTLS :** Debian 13 ne l'installe plus d'office (apt 3 est passé à OpenSSL), et sans lui FFmpeg ne démarrerait plus du tout.
  - **Un relais TLS dans le serveur :** il aurait fallu réécrire les adresses des playlists HLS, environ 200 lignes de Go à tenir.

**Ce qui change :**
- **La construction :** `--enable-openssl --enable-version3`, et les protocoles `https` et `tls` (`components.sh`). `build.sh` s'arrête si `https` manque.
- **Le paquet `.deb`** dépend de `libssl3 | libssl3t64`.
- **L'image Docker** installe `libssl3t64`.
- **L'archive** cite OpenSSL dans son message quand FFmpeg ne démarre pas.

**Les essais :**
- **La commande exacte du direct,** sur un flux HLS public en `https` (flux de test de Mux) : 8.1.3 répond « Protocol not found », 9.0.2 avec OpenSSL lit le flux et le découpe en segments (H.264 720p et AAC). Pareil sur le Pixel, en arm64, sous le compte qui lance FFmpeg pour le serveur.
- **Les certificats sont vérifiés :** FFmpeg 9 refuse un certificat auto-signé (« certificate verify failed »), avec les autorités de la machine (`ca-certificates`). Une chaîne dont le certificat est invalide ne se lit donc pas ; c'est voulu.
- **Les suites du moteur** passent, comme avant.
- **Le dossier livré** ne change pas : toujours 7 bibliothèques jointes, 57 Mo en amd64 et 35 Mo en arm64.

## Nvidia : la construction (2026-11-14)

Le serveur sait déjà se servir d'une carte Nvidia (`nvidia.go` : décodage NVDEC, `scale_cuda`, encodeurs `h264_nvenc` et `hevc_nvenc`). Mais notre FFmpeg ne construisait rien de tout cela : une machine Nvidia convertissait sur le processeur.

**Ce qui est construit :**
- **`nv-codec-headers` 11.1.5.4,** des en-têtes seulement, vérifiés par leur somme. FFmpeg ouvre lui-même les bibliothèques du pilote quand une carte est là. Rien n'est lié, rien n'est joint : toujours 7 bibliothèques, 57 Mo en amd64 et 35 Mo en arm64.
- **La branche 11.1** est la plus ancienne que FFmpeg 9 accepte : elle marche avec le plus de pilotes, 470.57 et après sous Linux. Elle a tout ce que le serveur demande (préréglages `p1` à `p7`, `-tune hq`, AQ spatiale).
- **`scale_cuda`** est compilé en PTX par clang (`--enable-cuda-llvm`), sans le kit CUDA de Nvidia. clang ne sert qu'à la construction.
- **`build.sh` s'arrête** s'il manque `h264_nvenc`, `hevc_nvenc`, `scale_cuda` ou le décodage HEVC par NVDEC.

**Sans carte,** FFmpeg refuse proprement (« Cannot load libcuda.so.1 »). Le serveur, qui essaie chaque capacité au démarrage, n'active donc pas Nvidia. Sur OVH, les suites du moteur passent comme avant, et le test Nvidia se saute faute de carte.

**Essayé sur une vraie carte le 2026-11-23** (RTX 3050 d'un portable, ci-dessous) : `TestNvidiaChainOnARealCard` et toute la suite du moteur passent. Il a fallu corriger le confinement, qui empêchait la carte de servir.

## La TV en direct sur la carte et sur la puce (2026-11-14)

Le direct de la Freebox (multiposte, H.264 entrelacé en 1080i ou 576i) est désentrelacé et converti pour les navigateurs (`server/internal/livetv`). Jusqu'ici, seul Nvidia y était essayé, avec deux encodeurs que notre FFmpeg ne construit pas (`h264_qsv`, `h264_amf`). Partout ailleurs, tout se faisait sur le processeur avec x264, y compris sur l'iGPU d'OVH et sur le Pixel.

**Mesuré sur France 2 HD (1440×1080 entrelacé) :**

| Machine, chaîne | Processeur |
|---|---|
| Pixel, logiciel d'avant (décodage, yadif, x264) | 118 s pour 30 s de chaîne, environ 4 cœurs |
| Pixel, puce : décodage MFC, bwdif, G2D, encodage MFC | 179 s pour 180 s, environ 1 cœur |
| OVH, logiciel (bwdif, x264) | 17,2 s pour 20 s |
| OVH, VAAPI : décodage, désentrelacement et encodage sur la carte | 1,2 à 1,8 s pour 20 s |

Les deux tiennent le temps réel. Sur le Pixel, 3 minutes de chaîne sont passées sans perte : 4 500 images, 90 segments.

**Ce qui change dans le serveur :**
- **bwdif remplace yadif.** Sur x86, ils coûtent pareil. Sur ARM, yadif n'a pas de code vectoriel : sur le Pixel, 52 s de processeur pour 30 s de chaîne, contre 22 s avec bwdif. À l'œil, l'image est au moins aussi nette. Le même jour, les films entrelacés convertis passent aussi à bwdif : sur le processeur, sur la puce du Pixel et pour les copies hors ligne. Toute la suite du moteur passe sur OVH avec FFmpeg 9, et la chaîne de la puce sort des images progressives sur le Pixel.
- **L'encodeur est cherché dans cet ordre :** Nvidia, VAAPI sur chaque nœud de rendu, la puce du Pixel, puis les autres. Chacun est essayé sur quelques images au démarrage.
- **Avec VAAPI,** tout reste sur la carte : décodage, `deinterlace_vaapi` (seulement les images entrelacées), encodage.
- **Avec la puce du Pixel :**
  - **le décodage par le MFC** donne les mêmes images que le logiciel, au bit près (477 sur 477) ;
  - **les paramètres du flux** sont remis à chaque image-clé (`dump_extra`). L'encodeur ne les met que dans l'en-tête global, et sans eux un segment TS ne se lit pas seul ;
  - **l'aspect :** l'encodeur n'écrit pas le rapport d'aspect, et le 1440×1080 en pixels 4:3 de la box s'afficherait écrasé. Le G2D le remet en pixels carrés avant l'encodage : 1920×1080, ou 1024×576 pour une chaîne en 576i.
- **Un test à lancer sur place** (`TestLiveChannelHere`) fait passer une vraie chaîne par les arguments du serveur, avec l'encodeur trouvé sur la machine, puis relit les segments. Sur le Pixel, il passe sur France 2 et France 3 en HD, et sur France 2 en SD. Sur OVH, il trouve VAAPI.

**Livré sur le Pixel** le 2026-11-17, avec le serveur 7c1361e.

## Un petit serveur ancien : portable i5 sans AVX, GTX 460M (2026-11-17)

Banc « zetta » : ASUS G73Jw sous Debian 13, noyau 6.12.
- **Processeur :** Core i5 M 480, 2 cœurs, 4 fils, SSE4.2 au plus, sans AVX. 7,6 Go de mémoire.
- **Carte :** GTX 460M (Fermi), pilote 390.

C'est le bas de la gamme qu'un serveur de maison peut encore être.

**Notre FFmpeg 9.0.2 y tourne** sans changement : x264, dav1d et le filtre de tons choisissent leurs routines au démarrage.

**La carte ne sert à rien à ProtoFlix :**
- **Pas d'encodeur :** NVENC n'existe qu'à partir de Kepler. Le serveur l'essaie, échoue proprement et convertit sur le processeur.
- **Pas de NVDEC :** il faut le pilote 470 avec nos en-têtes 11.1 (`cuMemAllocAsync`). Le FFmpeg 7.1 de Debian échoue aussi (`nvcuvid`).
- **Reste VDPAU,** que notre FFmpeg ne construit pas. Il décoderait le H.264 jusqu'au niveau 4.1, le MPEG-2, le VC-1 et le MPEG-4 ASP, sans HEVC ni 4K, c'est-à-dire seulement ce que le processeur décode déjà vite.

**Un défaut trouvé au démarrage, corrigé :** le confinement Landlock n'ouvrait que le dossier `bin` de notre FFmpeg, pas son `lib` voisin. Hors de `/usr`, FFmpeg ne démarrait pas et le serveur refusait toute conversion vidéo. Le Pixel n'était pas touché : son noyau 5.10 n'a pas Landlock.

**Vitesse de la chaîne du serveur sur le processeur** (`bench/vitesse.sh` : x264 comme `codecArgs`, 2 fils, filtre de tons dynamique pour le HDR ; 30 s de chaque film, en fois le temps réel) :

| Source | Décodage seul | Vers 720p | Vers 1080p |
|---|---|---|---|
| Tulsa, 1080p H.264 | 9,0 | **1,29** | 0,62 |
| Heart, 4K HEVC SDR | 1,0 à 1,05 | 0,39 à 0,48 | 0,25 |
| Forrest, 4K HEVC HDR10 | 1,35 | 0,46 | |
| Interstellar, 4K HEVC HDR10 | 1,25 | 0,62 | |

La température est montée à 72 °C, sans ralentissement.

- **Le test de vitesse du démarrage** donne 720p (`softwareMaxHeight`), et c'est juste pour une source 1080p : 1,29× en 720p, alors que le 1080p ne tient pas.
- **Une source 4K HEVC ne peut pas être convertie à temps,** quelle que soit la taille de sortie : la décoder prend déjà presque tout le processeur. Le test de vitesse ne chronomètre que l'encodeur. Le serveur lance donc ces lectures, qui s'arrêtent sans cesse pour charger.
- **Alléger ne suffit pas.** Sans filtre de boucle (`-skip_loop_filter all`), le décodage de Heart passe de 27,9 à 24,4 s pour 30 s. Avec en plus x264 en `superfast`, la conversion en 720p prend 48,5 s, soit 0,62×.
- **VDPAU n'est pas construit.** Avec le FFmpeg de Debian, il décode 30 s de Tulsa pour 2,3 s de processeur au lieu de 11 à 12 s, et la conversion en 720p en prend 19 % de moins. Mais cette carte ne décode ni le HEVC ni la 4K. Il faudrait aussi un serveur X, et ouvrir une connexion au confinement de FFmpeg.

**Ce qui change dans le serveur : il prévient, puis il lance** (choix de l'utilisateur) :
- **Au démarrage,** sans chaîne matérielle, il chronomètre aussi ses décodeurs H.264 et HEVC sur un échantillon qu'il fabrique (`softwareDecode`), en environ 3 s ici. Un échantillon se décode plus vite qu'un film : le facteur 0,6 les ramène aux films mesurés. Ici, il annonce 442 à 450 millions de pixels par seconde en H.264, contre 426 pour Tulsa, et 149 à 151 en HEVC, contre 147 pour Heart.
- **Avant la lecture,** une conversion faite toute sur le processeur reçoit la raison `server_too_slow`, avec la vitesse prévue, quand elle tombe sous le temps réel : décoder la source, puis encoder la sortie, sur les mêmes cœurs. Le web l'affiche sur la page du titre et dans le lecteur ; la TV et le mobile, dans le plan de lecture et sous l'indicateur de chargement.
- **Pendant la lecture,** le heartbeat répond `server_behind` quand le lecteur attend des images que la conversion n'a pas encore faites. C'est la règle du diagnostic des lectures. Le lecteur le dit, au plus toutes les deux minutes sur le web.
- **Essai de bout en bout ici** (serveur jetable, profil Firefox) : Heart 0,64×, Forrest 0,63× et Interstellar 0,47× sont signalés ; Tulsa ne l'est pas. La prévision est un peu optimiste (0,39 à 0,62× mesurés) : elle ne compte ni le filtre de tons ni la mise à l'échelle.

**La prévision compte ensuite toutes les étapes** (2026-11-17) : décodage, mise à l'échelle, tons, encodage, en temps écoulé, additionnés.
- **Au démarrage,** la mise à l'échelle est chronométrée de la 4K 8 bits vers le 720p, sur une image unie : `zscale` coûte pareil quoi qu'elle montre. Les tons le sont sur du 720p 10 bits. Chaque chaîne tourne sur 8 puis 56 images en boucle, deux fois ; seul l'écart du meilleur essai compte, ce qui écarte le démarrage de FFmpeg et ce que la machine fait d'autre.
- **Le HEVC est chronométré en 8 et en 10 bits.** Heart, en 8 bits, se décode 1,5 fois plus vite que les films 10 bits.
- **Une première version se trompait du simple au triple** sur la mise à l'échelle : chronométrée de 1080p 10 bits vers 720p, elle paraissait 3,5 fois plus lente que dans un vrai film (203 contre 660 à 780 millions de pixels par seconde sur le Pixel).
- **Le temps de processeur ne s'additionne pas mieux** que le temps écoulé : sur le Pixel, les étapes ajoutées poussent le travail sur les petits cœurs, où une seconde de processeur fait moins. Sur Heart, le décodage seul occupe déjà 5,6 cœurs sur 8.

Vérifié sur le processeur du Pixel 6 (8 cœurs, sans sa puce vidéo), avec la chaîne du serveur sur 30 s de chaque film, x264 sur 4 fils :

| Film | Mesuré, deux passes | Prévision, trois démarrages |
|---|---|---|
| Les Parfaits Arnaques en famille, 1080p H.264 → 1724×720 | 1,26 à 1,33× | 1,20 à 1,25× |
| Heart, 4K HEVC 8 bits → 1280×534 | 0,76 à 0,89× | 0,79 à 0,85× |
| Forrest, 4K HDR10 → 1280×534 | 0,56 à 0,62× | 0,57 à 0,60× |
| Interstellar, 4K HDR10 → 1280×720 | 0,47 à 0,58× | 0,43 à 0,45× |

**Pas encore vérifié sur zetta machine libre :** un serveur de jeu y tournait, et sa charge a changé pendant les mesures. Sous cette charge, la prévision y était pessimiste : Tulsa 0,88× prévu pour 1,07× mesuré, ce qui afficherait l'avertissement à tort. Le facteur 0,5 de l'encodeur est peut-être un peu bas pour cette machine.

## Les réglages x264 plus rapides, quand le processeur ne suit pas (2026-11-20)

Quand la prévision donne moins de 1,1× avec le réglage habituel (`veryfast`, `subme=4`), le serveur prend le premier réglage plus rapide qui suit : `veryfast` seul, puis `superfast`. Au démarrage, il chronomètre les trois comme le premier. L'avertissement ne paraît plus que si même `superfast` ne suit pas, avec sa vitesse.

**Vitesse**, processeur du Pixel 6 sans sa puce vidéo, toute la chaîne du serveur sur 30 s, x264 sur 4 fils :

| Film | `veryfast`, `subme=4` | `veryfast` | `superfast` | `superfast`, `subme=4` | `ultrafast` |
|---|---|---|---|---|---|
| Parfaits Arnaques, 1080p → 1724×720 | 1,40× | 1,80× | 2,73× | 1,84× | 3,75× |
| Heart, 4K HEVC 8 bits → 1280×534 | 0,93× | 0,96× | 1,08× | 0,94× | 1,12× |
| Forrest, 4K HDR10 → 1280×534 | 0,63× | 0,66× | 0,69× | 0,65× | 0,73× |

Sur la 4K, c'est le décodage qui manque : décoder et filtrer seulement, sans encoder, va à 1,40× (Heart) et 0,82× (Forrest). Un réglage plus rapide n'y gagne que 10 à 15 %, assez pour Heart, pas pour Forrest.

**Qualité**, banc `bench/preset.sh` (OVH), mêmes 7 scènes en 720p, CRF 15 plafonné. Écart au réglage habituel, VMAF moyen / 5 % pires images :

| Plafond | `veryfast` | `superfast` | `ultrafast` |
|---|---|---|---|
| 2 Mb/s, tous au plafond | −0,1 à −0,7 / jusqu'à −3,2 | −0,2 à −2,5 / jusqu'à −7,8 (feu) | jusqu'à −7,1 / −16,6 |
| Débit de la source, jusqu'à 8 Mb/s | −0,1 à −0,4 / jusqu'à −0,9 | −0,4 à +1,4, pour 1,2 à 2,5 fois plus de débit | jusqu'à −1,1 / −2,3 (détail), autant de débit |

- **`veryfast` seul** ne perd presque rien et gagne 29 % sur le 1080p : premier palier.
- **`superfast`** coûte cher sous un petit plafond, mais une image en retard fait attendre le lecteur, ce qui est pire : second palier.
- **`ultrafast`** abîme trop les scènes difficiles (feu, détail) pour quelques pour cent de plus sur la 4K. **`superfast` avec `subme=4`** va à peine plus vite que `veryfast`. Écartés.
- En 1080p au débit de la source, `superfast` dépense 5 à 13 % de bits de plus que le réglage habituel et perd jusqu'à 1,1 point en moyenne.

## Un portable hybride : Ryzen 5 5600H, iGPU Vega et RTX 3050 (2026-11-23)

Le portable de l'utilisateur, démarré sur une clé Ubuntu 26.04 (noyau 7.0, Mesa 26, pilote Nvidia 595.84 en modules ouverts). Le FFmpeg 9.0.2 de ProtoFlix pour amd64, des extraits de 45 s des films du Pixel, coupés sans réencodage. Chaque mesure suit la chaîne exacte que le serveur choisit sur cette machine (décision, puis arguments du moteur). Secteur branché, rien d'autre de lourd.

**Vitesse**, en multiples du temps réel, vers 1080p puis 720p :

| Film | RTX 3050 | iGPU AMD | Processeur seul |
|---|---|---|---|
| Parfaits Arnaques, 1080p H.264 | lu tel quel ; 14,5× en 720p | lu tel quel ; 16,6× | lu tel quel ; 7,0× |
| Heart, 4K SDR | 7,3× / 15,1× | 5,9× / 6,9× | 2,7× / 4,2× |
| Forrest, 4K HDR10 | 6,5× / 13,0× | 3,4× / 4,2× | 2,2× / 3,2× |
| Interstellar, 4K HDR10 | 7,0× / 13,7× | 3,1× / 3,8× | 2,2× / 3,1× |
| Avatar, 4K Dolby Vision | 5,4× / 11,1× | 2,9× / 3,6× | 1,7× / 2,5× |

- **La RTX** décode, réduit et encode sur la carte. En HDR, l'image réduite descend en mémoire pour les tons, puis remonte à l'encodeur.
- **L'iGPU AMD** n'a pas de filtre de tons en VA-API : les tons se font sur le processeur. En HDR, il plafonne vers 3,5× quoi qu'on change (décodage sur le processeur, x264, deux fils de filtres) : la mémoire est partagée entre le processeur et la carte. Rien à gagner là.
- **Le processeur seul** suit partout : ni avertissement, ni réglage x264 plus rapide.
- **Le serveur choisit la RTX** quand son pilote est chargé, l'iGPU AMD sinon. Avec `nouveau` sur la RTX, il prend bien l'iGPU (renderD129), pas la carte sans VA-API.

**Trois défauts trouvés et corrigés en chemin :**
- **Le confinement des moteurs empêchait la carte Nvidia de servir.** Les tests, qui lancent FFmpeg sans confinement, la trouvaient, mais le vrai serveur retombait sur l'iGPU. cuInit échouait (« CUDA_ERROR_OPERATING_SYSTEM ») pour deux raisons :
  - CUDA nomme ses fils dans `/proc/self/task/…/comm`, ouvert avec O_TRUNC, ce que Landlock refusait ;
  - il écoute sur une socket Unix abstraite à son nom (`@cuda-uvmfd-<pid>-…`, SEQPACKET), que le filtre seccomp refusait.

  Avec une carte Nvidia, un moteur reçoit désormais son propre `/proc/<pid>` et les seules sockets Unix SEQPACKET (`sandbox.Policy.OwnProc`, vérifié par la sonde hostile). Les autres lectures de `/proc` que CUDA tente (`cpuinfo`, `mmap_min_addr`, `devices`) ne lui sont pas nécessaires.
- **Le pilote recompilait `scale_cuda` à chaque lecture : 4,4 s.** Le filtre est construit en PTX, que le pilote compile pour la carte puis garde dans `~/.nv/ComputeCache`. Or le dossier personnel d'un moteur est celui de sa conversion, neuf à chaque fois, et un cache partagé en lecture seule est ignoré par le pilote. Le serveur remplit donc un cache au démarrage, à partir d'une image qu'il dessine (aucun fichier lu). Chaque conversion sur la carte en reçoit une copie à elle (5,7 Mo) : ce qu'un fichier hostile y ferait écrire n'atteint aucune autre lecture.
- **La carte endormie ajoute 1,6 s.** Sur un portable, la RTX s'éteint 5 s après sa dernière utilisation (D3cold) ; la réveiller prend 1,8 s, et elle reste ensuite éveillée 10 à 20 s. La prévision du plan, que la page d'un film demande avant le bouton Lecture, la réveille désormais en arrière-plan : au plus une fois toutes les 5 s, et seulement pour une conversion sur la carte.

**Premier segment, mesuré par l'API du vrai serveur** (session créée, puis premier segment lu), carte endormie avant chaque essai :

| Film | Avant | Cache CUDA | Cache, et réveil par la page 3 s avant |
|---|---|---|---|
| Heart, 4K SDR → 1080p | 6,46 s | 2,22 s | 0,72 s |
| Forrest, 4K HDR10 → 1080p | | 2,31 s | 0,77 s |
| Avatar, 4K Dolby Vision → 1080p | | 2,52 s | 1,02 s |

Avec un réveil 1 s seulement avant : 1,31 s. Seul le site demande la prévision à l'ouverture d'une page ; les applications TV et mobile ne la demandent pas encore.

**Un faux défaut :** le tout premier passage après le chargement du pilote est lent (6,1× au lieu de 14,5× sur Parfaits Arnaques), puis plus jamais.

### Étapes B et C sur la RTX : HEVC en sortie, HDR10 gardé

La chaîne Nvidia fait maintenant ce que l'iGPU faisait déjà :
- **le HDR10 gardé** vers un écran HDR : `scale_cuda=…:format=p010le`, puis `hevc_nvenc -profile:v main10 -tag:v hvc1`, l'image restant sur la carte ;
- **le HEVC en sortie** vers un client qui le lit, au même débit que le H.264.

Au démarrage, le serveur s'en assure :
- la carte fait du HEVC, en 8 et en 10 bits, puis le relit ;
- un flux HDR10 de x265 traverse la chaîne exacte de lecture ;
- la sortie dit encore BT.2020, PQ, son mastering display et MaxCLL.

`hevc_nvenc` réécrit ces métadonnées sans rien de plus. Par l'API du vrai serveur :
- une TV HDR reçoit pour Forrest du HEVC Main 10 en 1920×802, avec mastering display et MaxCLL ;
- une TV SDR qui lit le HEVC reçoit pour Heart du HEVC Main.

**Qualité**, banc `bench/hevc-nvidia.sh` : chaque scène est faite comme le serveur la fait sur la carte, puis gardée sans perte ; les deux encodeurs de la carte partent de cette même image, avec les réglages du serveur (p7, hq, AQ spatiale, VBR). VMAF moyen / moyenne des 5 % pires images :

| Scène (10 s) | H.264 12 Mb/s | **HEVC 12 Mb/s** | HEVC 8 Mb/s | H.264 8 Mb/s | HEVC 4 Mb/s | H.264 4 Mb/s |
|---|---|---|---|---|---|---|
| Heart, a | 96,78 / 95,43 | **96,90 / 95,59** | 96,27 / 94,66 | 95,99 / 94,54 | 94,80 / 92,50 | 94,20 / 91,52 |
| Heart, b | 96,48 / 94,22 | **96,71 / 95,49** | 96,02 / 93,64 | 95,55 / 91,25 | 94,46 / 88,96 | 93,41 / 83,85 |
| Heart, c | 97,06 / 89,03 | **97,78 / 93,34** | 95,55 / 87,25 | 93,82 / 78,24 | 88,46 / 71,89 | 84,90 / 62,13 |
| Forrest, a | 97,29 / 96,47 | **97,66 / 96,95** | 97,26 / 96,46 | 96,97 / 96,09 | 96,17 / 95,04 | 95,83 / 94,82 |
| Forrest, b | 99,75 / 97,44 | **99,75 / 97,01** | 99,58 / 96,51 | 99,60 / 96,88 | 98,50 / 94,30 | 98,56 / 95,04 |
| Interstellar, a | 98,77 / 96,95 | **98,89 / 97,06** | 98,68 / 96,66 | 98,57 / 96,78 | 97,91 / 95,58 | 97,45 / 95,31 |
| Interstellar, b | 97,72 / 96,66 | **97,81 / 96,65** | 97,67 / 96,66 | 97,67 / 96,63 | 97,12 / 95,90 | 96,79 / 95,40 |
| Avatar | 99,08 / 95,65 | **99,10 / 95,57** | 98,66 / 94,50 | 98,41 / 94,68 | 96,83 / 91,84 | 95,19 / 90,45 |
| Parfaits Arnaques (1080p) | 97,24 / 94,61 | **97,05 / 94,57** | 96,39 / 93,59 | 96,59 / 93,89 | 94,95 / 91,64 | 94,45 / 90,67 |

- **À débit égal**, le HEVC gagne ou fait jeu égal : de −0,19 (Parfaits Arnaques) à +0,72 point en moyenne. Sur les pires images, il gagne jusqu'à 4,3 points (Heart, c), au pire 0,4 de moins (Forrest, b).
- **Plus le débit baisse, plus il gagne** : à 4 Mb/s, jusqu'à 3,6 points en moyenne et 9,8 sur les pires images (Heart, c).
- **Avec un tiers de débit en moins**, il égale le H.264 sur 6 scènes sur 9, à 0,5 point près. Il reste derrière sur les scènes les plus difficiles (Heart, c : −1,5), moins nettement que sur l'UHD 750.
- **Retenu**, comme pour l'iGPU : le débit ne change pas, et le serveur sort du HEVC vers les clients qui le lisent. Chrome et Firefox gardent le H.264.
- **Méthode** : les extraits, coupés sans réencodage, ont des horodatages irréguliers. VMAF apparie donc les images par leur rang (`setpts=N/TB`), sans quoi il les décalait (VMAF vers 80, pires images à 0).

### Étape C sur l'iGPU AMD : son HEVC ne vaut que sous 6 Mb/s

Même banc (`bench/hevc-card.sh`, `CARD=vaapi`), sur l'iGPU Vega du Ryzen 5 5600H (VCN 2.0, Mesa 26), avec x264 réglé comme le serveur pour repère. VMAF moyen / 5 % pires images :

| Scène | H.264 12 | HEVC 12 | HEVC 8 | H.264 8 | HEVC 4 | H.264 4 | x264 8 | x264 4 |
|---|---|---|---|---|---|---|---|---|
| Heart, a | **96,88 / 95,61** | 96,50 / 94,32 | 95,58 / 93,93 | 95,95 / 94,56 | 93,93 / 91,06 | 93,74 / 91,02 | 95,15 / 92,52 | 93,27 / 89,72 |
| Heart, b | **96,62 / 95,02** | 96,35 / 94,53 | 95,34 / 93,72 | 95,63 / 92,71 | 93,59 / 88,57 | 93,09 / 85,43 | 94,78 / 90,69 | 92,68 / 84,21 |
| Heart, c | 95,60 / 89,30 | **96,23 / 90,49** | 92,83 / 84,80 | 91,33 / 82,06 | 84,09 / 71,17 | 79,61 / 64,20 | 91,50 / 72,10 | 82,31 / 57,54 |
| Forrest, a | **97,59 / 96,98** | 97,20 / 96,50 | 96,28 / 95,41 | 96,94 / 96,18 | 94,50 / 93,32 | 95,04 / 92,43 | 95,93 / 95,02 | 95,19 / 93,77 |
| Forrest, b | **99,49 / 95,84** | 99,37 / 95,57 | 98,58 / 94,11 | 98,64 / 93,89 | 96,21 / 88,99 | 95,71 / 88,41 | 99,19 / 95,92 | 97,44 / 91,73 |
| Interstellar, a | **98,72 / 96,70** | 98,52 / 96,23 | 98,03 / 95,33 | 98,31 / 96,17 | 96,56 / 93,15 | 96,50 / 93,39 | 97,95 / 95,66 | 96,76 / 93,97 |
| Interstellar, b | **97,82 / 96,95** | 97,52 / 96,52 | 97,13 / 95,87 | 97,46 / 96,31 | 96,14 / 93,60 | 96,31 / 93,61 | 96,67 / 95,42 | 96,25 / 94,74 |
| Avatar | **99,27 / 96,18** | 99,05 / 95,20 | 98,63 / 94,16 | 98,47 / 94,32 | 96,33 / 90,72 | 94,28 / 87,53 | 97,81 / 93,73 | 94,33 / 89,67 |
| Parfaits Arnaques | **97,63 / 95,79** | 97,29 / 95,64 | 96,59 / 94,26 | 96,94 / 94,89 | 95,05 / 92,15 | 94,96 / 90,91 | 95,73 / 92,97 | 93,74 / 89,15 |

- **À 12 Mb/s, le débit du serveur, le HEVC d'AMD perd** sur 8 scènes sur 9 : de 0,1 à 0,5 point en moyenne, jusqu'à 1,3 sur les pires images. À 8 Mb/s, c'est partagé.
- **À 4 Mb/s, il gagne** sur la plupart des scènes : jusqu'à 4,5 points en moyenne et 7 sur les pires images (Heart, c), 2 sur Avatar.
- **Retenu**, comme pour la puce du Pixel : sur une carte AMD (pilote `amdgpu`), le HEVC n'est pris que si le flux est tenu à 6 Mb/s ou moins (`HEVCMaxBitrate`). Le HDR10 gardé reste en HEVC, seul moyen de le garder.
- **L'encodeur H.264 d'AMD fait mieux que x264** réglé comme le serveur, à débit égal, sur 8 scènes sur 9.
- **Défaut trouvé en chemin :** son HEVC sortait avec 8 lignes de trop. Une hauteur qui n'est pas un multiple de 16 est arrondie à 16 dans les en-têtes du pilote, mais à 8 dans ceux de FFmpeg : 1920×802 se décodait en 1920×810. Le serveur le détecte au démarrage (`HEVCHeight16`). Sur une telle carte, il encode alors le HEVC à la hauteur arrondie à 16 vers le bas : 802 devient 800, 1080 devient 1072.
- **Méthode :** le FFmpeg de notation (8.1) lisait ces flux à 810 lignes. Chaque encodage est donc décodé d'abord par le FFmpeg de ProtoFlix.

### Face à Jellyfin et Emby, sur le portable (2026-11-23)

Le banc de `docs/testing/benchmarks/ovh-protoflix-jellyfin-emby.md`, refait sur le portable : Jellyfin 12.4 et Emby 4.10.2 installés par leurs paquets officiels, ProtoFlix en service systemd, un seul à la fois. Le client est le même navigateur, qui ne lit que du H.264 8 bits et de l'AAC en 1080p au plus. Les extraits font 2 minutes. Deux passes à l'identique.

Ce que montre la première série :
- **ProtoFlix est devant au démarrage et dans les sauts** partout. Sur l'iGPU AMD et sur le processeur, Jellyfin met 4 à 8 s par saut, ProtoFlix 0,8 à 2,3 s.
- **En HDR, Jellyfin fait les tons sur la carte** (`tonemap_cuda` sur la RTX), là où ProtoFlix les faisait sur le processeur. Sur la RTX, il dépensait 6 à 20 fois moins de processeur.
- **En mode « AMD », Jellyfin mappait ses tons avec l'OpenCL… de la RTX.** Sa chaîne décode et encode sur l'iGPU, mais `tonemap_opencl` prend le premier appareil OpenCL. Or l'iGPU n'en avait pas : Mesa ne le propose qu'avec `mesa-opencl-icd` et `RUSTICL_ENABLE=radeonsi`. Ses chiffres HDR « AMD » profitent donc de la carte Nvidia. Sur une machine AMD seule, il lui faudrait l'OpenCL de Mesa.
- **En vitesse pure, Jellyfin va plus vite parce qu'il en fait moins** :
  - NVENC en préréglage p1 contre p7 pour ProtoFlix ;
  - sur le processeur, x264 en CRF 23 avec `subme=0`, contre CRF 15 et `subme=4` ;
  - Emby, lui, ne mappe pas les tons HDR.

### Les tons sur la RTX : `tonemap_protoflix_cuda`

Le filtre de tons de ProtoFlix, porté sur la carte. Il prend du P010 réduit par `scale_cuda` et rend du NV12 que NVENC encode directement : l'image ne quitte plus la carte.
- **Les mêmes calculs, à partir des mêmes tables**, envoyées une fois sur la carte. clang compile le filtre en PTX sans la bibliothèque mathématique de Nvidia.
- **Le même pic de scène :**
  - la carte compte l'échantillon de chaque image dans un histogramme de 1024 cases ;
  - le serveur le relit et lisse le pic comme le filtre du processeur.
- **HDR10 et HLG.** Le Dolby Vision profil 5 restait au filtre du processeur, jusqu'à son portage (plus bas).
- **Au démarrage**, le serveur vérifie le filtre sur un flux 10 bits fait par la carte, par la chaîne exacte de lecture (`Hardware.ToneFilterCUDA`). Son module est mis dans le cache CUDA avec celui de `scale_cuda`.

**Même image** que le filtre du processeur : 50 à 52 dB de PSNR, le minimum restant au-dessus de 50 dB sur toutes les images (Forrest et Interstellar, 10 s chacun).

**Deux minutes de 4K HDR10 vers 1080p**, chaîne du serveur, RTX 3050 :

| Film | Tons sur le processeur | Tons sur la carte |
|---|---|---|
| Forrest | 14,1 s, 47,7 s de processeur | 13,9 s, 3,7 s de processeur |
| Interstellar | 19,9 s, 67,5 s de processeur | 19,6 s, 4,9 s de processeur |

La durée ne change pas : c'est NVENC en p7 qui limite, pas les tons.

**Par l'API du vrai serveur**, ProtoFlix · Jellyfin :

| Extrait | Premier segment | Processeur sur 30 s | Sauts |
|---|---|---|---|
| Interstellar HDR | **0,81 s** (1,01 avant) · 0,76–3,56 s | 2,8 s (14,6 avant) · 1,6 s | **0,91–0,99 s** (1,15–1,2 avant) · 0,4–1,3 s |
| Forrest HDR | **0,66–0,71 s** (0,81 avant) · 0,65 s | 0,7–0,8 s (10 avant) · 0,5–0,7 s | **0,76–0,87 s** (0,9–1,0 avant) · 0,3–1,0 s |

Jellyfin servait encore ses 30 premières secondes 2,5 fois plus vite (1,1–1,4 s contre 2,6–3,7 s), grâce à son préréglage p1. Avec p4, c'est rattrapé : voir les réglages de NVENC plus bas.

### Plusieurs conversions à la fois

N conversions de 2 minutes en même temps, avec la chaîne du serveur, 4K vers 1080p. Vitesse de chacune, en multiples du temps réel :

| Carte | 1 | 2 | 3 | 4 | 6 |
|---|---|---|---|---|---|
| RTX, HDR10 (tons sur la carte) | 8,6× | 4,4× | | 2,2× | **4 sur 6 échouent** : mémoire de la carte épuisée |
| RTX, SDR | 9,0× | 4,5× | | 2,3× | 1,5× |
| iGPU AMD, HDR10 | 3,9× | 2,5× | 1,6× | 1,18× | |
| iGPU AMD, SDR | 6,0× | 3,0× | 2,0× | 1,46× | |

- **Sur la RTX, NVENC se partage** : environ 8,7 fois le temps réel en tout, en p7 (21 fois en p4 : voir les réglages de NVENC). Ses 4 Go ne tiennent pas 6 décodages 4K HDR. La limite du serveur, 4 conversions à la fois, tient avec 2,2× chacune ; une carte de 2 Go en tiendrait moins.
- **Sur l'iGPU AMD, c'est le processeur qui limite en HDR.** Les tons y coûtent 22 s de processeur par minute de film en 1080p, contre 1,5 s pour tout le reste de la chaîne. Quatre conversions HDR à la fois tiennent de justesse.

**Essayé et écarté : les tons en OpenCL sur l'iGPU AMD** (2026-11-24). Le filtre de tons a été porté en OpenCL, comme en CUDA, puis passé par l'OpenCL de Mesa (rusticl, `mesa-opencl-icd`).
- **Pourquoi par la mémoire :** FFmpeg ne partage aucune image entre VA-API et OpenCL sur une carte AMD. Chaque image fait donc l'aller-retour par la mémoire, comme chez Jellyfin.
- **La même image** que le filtre du processeur : 67 dB de PSNR.
- **Moitié moins de processeur**, 12,4 s au lieu de 24 s par minute de film.
- **Mais plus lent :**
  - seul : 20,2 s au lieu de 14,6 s par minute de film ;
  - à 4 à la fois : 0,95 fois le temps réel chacune, contre 1,20 sur le processeur ;
  - à 3 : 1,34 contre 1,64.
- **Pourquoi :** les copies de rusticl et l'attente de chaque image coûtent plus que ce que les tons font gagner.
- **Abandonné**, et OpenCL n'entre pas dans le FFmpeg de ProtoFlix : une dépendance de moins, et rien à installer de plus pour l'utilisateur.

### Les réglages de NVENC : p4, sans AQ spatiale (2026-11-24)

**Le banc.** `bench/encoder-settings.sh` sur la RTX 3050 :
- les 9 scènes de 10 s de l'étape A, préparées comme le fait le serveur sur la carte (1080p, tons compris) et gardées sans perte ;
- chaque réglage part de cette même image, sous la même limite de débit ;
- la mesure : VMAF moyen et moyenne des 5 % d'images les pires.

Le serveur faisait p7, `tune hq`, VBR, avec l'AQ spatiale.

**Ce qui a été mesuré :**
- **L'AQ spatiale fait perdre des points partout :**
  - de 0,2 à 0,6 point de VMAF moyen sur chaque scène, autant sur les pires images, en H.264 comme en HEVC ;
  - VMAF ne voit pas tout ce que vise l'AQ (les aplats), mais il n'y a pas eu de dégradé visible sans elle sur ces scènes.
- **p4 vaut p7** une fois l'AQ retirée :
  - à 0,1 point près en moyenne, à 12 et à 4 Mb/s ;
  - 25 à 40 % d'images par seconde en plus (155–180 contre 100–150).
- **p1, le réglage de Jellyfin :**
  - à 12 Mb/s, il vaut p4 ;
  - à 4 Mb/s, il perd 2 à 6 points sur les pires images dans six scènes sur neuf ;
  - il ne gagne que sur heart-c, la scène la plus dure : 73,9 contre 67,5.
- **Sans effet mesurable :** l'avance (`rc-lookahead`), l'AQ temporelle, les B-frames de référence, et `tune hq` à p4, qui est déjà la valeur par défaut.
- **En HEVC à 6 Mb/s,** p4 sans AQ fait mieux que l'ancien réglage :
  - de +0,1 à +0,8 en moyenne sur chaque scène ;
  - 10 à 40 % plus vite ;
  - une seule exception : forrest-b, −0,3 sur les pires images.

**Retenu :** p4, `tune hq`, VBR, sans AQ spatiale, pour le H.264 et le HEVC (`nvidiaCodec`). Les tableaux complets sont dans `/opt/pf/es-nvenc*.txt` sur le banc. Le HDR10 gardé (main10) n'a pas été mesuré ainsi ; il prend le même réglage.

**Dans le serveur**, mesuré avec `banc_portable.py` et `conc.sh`. Deux passages identiques pour chaque version.

Démarrage et sauts, p7 → p4 :

| Extrait | Premier segment | 30 premières secondes | Processeur sur 30 s | Sauts |
|---|---|---|---|---|
| Heart SDR | 2,22 → **2,01 s** | 3,1 → **1,27 s** | 2,3 → 1,7 s | 0,86 → **0,66 s** |
| Interstellar HDR | 0,81 → **0,56 s** | 3,74 → **1,72 s** | 2,8 → 2,0 s | 0,93 → **0,71 s** |
| Forrest HDR | 0,66 → **0,51 s** | 2,61 → **1,42 s** | 0,7 → 0,6 s | 0,80 → **0,63 s** |

Les 30 premières secondes arrivent maintenant aussi vite que chez Jellyfin (1,1–1,4 s).

**Le premier segment de Heart, 2 s au lieu de 0,5 : c'est le réveil de la carte** (2026-11-24). En dehors du serveur, jusqu'au deuxième segment HLS écrit, avec les commandes du serveur :

| Essai | Premier segment |
|---|---|
| Heart, son EAC3 vers AAC 5.1, premier essai de la série | 2,03 s |
| Heart, même commande, plus loin dans la série | 0,46 s |
| Heart sans son, ou son copié | 0,45 s |
| Forrest, après 15 s de repos (RTX en `suspended`) | 2,09 s |
| Heart juste après | 0,46 s |

- **La RTX dort** (D3cold) 5 s après usage, et son réveil coûte 1,6 s. Dans le banc, Heart est la première conversion faite sur la carte : Parfaits ne fait que copier sa vidéo.
- **Le site réveille la carte** à l'ouverture de la page d'un titre (`Service.Preview`). Le banc ne l'ouvre pas.
- **Rien à corriger dans FFmpeg.** Les applications TV et mobile doivent demander la prévision du plan à l'ouverture d'une page, comme le site (Reste à faire).

Plusieurs conversions de 2 minutes, 4K vers 1080p à 8 Mb/s. Vitesse de chacune, en multiples du temps réel, p7 → p4 :

| | 1 | 2 | 4 | 6 |
|---|---|---|---|---|
| SDR | 9,0 → **20,9×** | 4,5 → **10,5×** | 2,3 → **5,3×** | 1,5 → **3,6×** |
| HDR10, tons sur la carte | 8,7 → **18,3×** | 4,4 → **9,2×** | 2,2 → **4,7×** | 3 sur 6 échouent : mémoire de la carte |

- **NVENC limitait toute la chaîne.** p4 fait plus que doubler ce qu'il produit, environ 21 fois le temps réel en tout au lieu de 9.
- **La limite reste la mémoire de la carte** en 4K HDR : les 4 Go ne tiennent pas 6 décodages, même si l'encodeur suivrait. La limite de 4 conversions à la fois (`nvidiaMaxEncodes`) reste donc ; chacune va maintenant à 4,7× le temps réel au lieu de 2,2×.

### L'encodeur de l'iGPU AMD : on garde son réglage par défaut (2026-11-24)

Même banc, H.264 à 4 Mb/s, Mesa 26.0 (radeonsi, Renoir).

**Ce qui ne s'applique pas :**
- QVBR : le pilote n'offre que VBR, CBR et CQP ;
- les B-frames (`-bf 2`) : sans effet, le flux est identique.

**`-compression_level`, le niveau de qualité :**
- **niveau 0** : c'est le défaut ;
- **niveau 1** : à éviter, il gâche l'image (heart-b : 29 sur les pires images, contre 85) ;
- **niveaux 2 et 3** : identiques entre eux et proches du défaut ;
- **niveaux 4 à 7** : identiques entre eux ;
  - +0,1 à +0,5 point de VMAF moyen ;
  - sur les pires images, de −1,1 à +1,6 ;
  - mais 15 à 37 % plus lents (127–167 images/s contre 178–228).

**Retenu :** le défaut. Le gain est petit, et la vitesse compte plus ici, où plusieurs conversions se partagent l'encodeur (voir plus haut).

### Les tons en Vulkan sur l'iGPU AMD : essais (2026-11-24)

Essayé avec le FFmpeg d'Ubuntu (Vulkan, libplacebo) et RADV (Mesa 26.0, Renoir), sur Forrest 4K HDR10.

**Le chemin :**
- **Décodage VA-API, puis Vulkan :** l'image passe bien sans copie (`hwmap`). Mais libplacebo refuse sa disposition en mémoire (`VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT`).
- **Décodage Vulkan, puis VA-API pour l'encodage :** le fichier sort vide, sans erreur.
- **Tout en Vulkan** (décodage, filtres, `h264_vulkan`) : fonctionne.

**Ce qui coûte**, pour 30 s de film :

| Étape | Temps | Processeur |
|---|---|---|
| décodage Vulkan seul | 4,35 s | 0,9 s |
| décodage VA-API seul | 4,02 s | 0,8 s |
| + `scale_vulkan` vers 1080p + un filtre simple | 4,48 s | 1,5 s |
| + libplacebo (tons, 4K vers 1080p), même allégé | 14,8 s | 2,3 s |
| chaîne du serveur (tons sur le processeur) | ≈ 7,8 s | ≈ 12,5 s |

- **libplacebo est trop lent ici,** deux fois plus que le processeur, quels que soient ses réglages.
- **Un filtre simple en 1080p, après la mise à l'échelle, ne coûte presque rien.** Notre filtre de tons, une table par pixel comme en CUDA, devrait s'en approcher.
- **À 4 à la fois,** la chaîne Vulkan (décodage, 1080p, filtre simple) tient 1,9 fois le temps réel chacune, contre 1,18 pour la chaîne HDR du serveur.
- **`h264_vulkan` vaut `h264_vaapi` :** de +0,06 à +0,16 de VMAF au même débit, sur 3 scènes à 4 Mb/s. C'est le même encodeur matériel.

### `tonemap_protoflix_vulkan` : les tons sur la carte AMD (2026-11-24)

Construit d'après ces essais.

**Le filtre** (`filters/vf_tonemap_protoflix_vulkan.c`, `filters/vulkan/*.comp.glsl`, correctif 0018) :
- celui de CUDA, en Vulkan : P010 en entrée, NV12 BT.709 en sortie ;
- les mêmes tables, envoyées une fois sur la carte ;
- le pic de chaque scène compté sur la carte (1024 cases), puis lissé comme sur le processeur ;
- PQ et HLG. Le Dolby Vision profil 5 restait au filtre du processeur, jusqu'à son portage (plus bas).

**La construction :**
- les en-têtes de Khronos seulement, Vulkan-Headers 1.4.335 : ceux de Debian 12 sont trop vieux pour FFmpeg 9 ;
- les shaders compilés en SPIR-V par le glslang de Debian 12 (`glslang-tools`) : aucun compilateur dans FFmpeg ;
- FFmpeg charge lui-même `libvulkan.so.1` à l'exécution ;
- les décodeurs Vulkan en shaders (APV, DPX, FFV1, ProRes) sont retirés : glslang 12 ne les compile pas, et aucune vidéothèque n'en a besoin.

**Dans le serveur** (`ffmpeg/vulkan.go`) :
- au démarrage, sur la machine VA-API, la chaîne entière est essayée sur un flux 10 bits fait par la carte, en H.264 et en HEVC : décodage Vulkan, `scale_vulkan`, notre filtre, `h264_vulkan` ou `hevc_vulkan`. C'est `Hardware.ToneFilterVulkan` ;
- une conversion qui fait des tons passe alors par Vulkan de bout en bout. Toutes les autres restent en VA-API ;
- la carte est ouverte par son nœud DRM (`vulkan=vk@dr`), pas par l'ordre de Vulkan, où la RTX vient d'abord.

**Corrigé en route :** un plantage à la toute fin d'un film, pas avec `-t`. `scale_vulkan` était libéré avant notre filtre, et ses images, encore tenues par nos exécutions, revenaient à un contexte détruit. Le filtre garde maintenant une référence au contexte de ses images d'entrée jusqu'à la libération de ses exécutions.

**L'image :** à 50–52 dB de PSNR de celle du filtre du processeur, à partir de la même image réduite (Forrest, Interstellar, Avatar).

**Les clés :** une IDR toutes les 2 s, en H.264 comme en HEVC. Le HEVC de Vulkan sort à sa taille : il n'a pas le défaut de hauteur de VA-API.

**La vitesse**, Forrest HDR10 4K vers 1080p à 8 Mb/s, 2 minutes :

| | VA-API + tons sur le processeur | Vulkan |
|---|---|---|
| Seule | 30,1 s (4,0×), processeur 50 s | **22,7 s (5,3×), processeur 3,4 s** |
| 4 à la fois | 1,18× chacune | **1,32× chacune**, processeur 18 s en tout |
| 6 à la fois | | 0,88× chacune |

- Notre filtre ajoute 2 s aux 20,7 s de la chaîne Vulkan sans tons.
- Désormais, c'est le bloc vidéo de la carte qui limite, comme pour le SDR en VA-API (1,46× à 4).

**Dans le serveur, confiné**, sur 30 s de lecture (`banc_portable.py`, mode AMD, deux passages identiques) :

| Extrait | Processeur | 30 premières secondes | Premier segment | Sauts |
|---|---|---|---|---|
| Interstellar HDR | 17–21 → **3,5 s** | 8,9–17 → **6,9 s** | 0,91–1,46 → **0,71 s** | 1,16–1,26 → **0,93–1,11 s** |
| Forrest HDR | 11,4 → **0,9 s** | 6,9 → **5,1 s** | 0,71 → **0,61 s** | 0,80–1,10 → **0,65–0,98 s** |

Le confinement n'a rien demandé de plus : le chargeur Vulkan et RADV lisent `/usr` et `/sys`, déjà ouverts. Le cache de shaders de Mesa, dans le dossier personnel, est refusé : il travaille sans.

**Sur la machine :** il faut `libvulkan1` et les pilotes Vulkan de Mesa. Sinon, ou avec un Mesa dont RADV ne décode pas encore la vidéo d'office, l'essai du démarrage échoue et les tons restent sur le processeur.

**Ce que coûte le chemin du processeur**, décomposé (2026-11-24). Forrest 4K HDR10, 60 s, décodé et réduit en 1920×802 par VA-API, sortie vers `-f null` :

| Chaîne après `scale_vaapi` | Durée | Processeur |
|---|---|---|
| rien (l'image reste sur la carte) | 7,5 s | 1,4 s |
| `hwdownload` en P010 | 8,2 s | 4,1 s |
| `hwdownload` en NV12, puis `hwupload` | 10,1 s | 3,9 s |
| `hwdownload`, `tonemap_protoflix` dynamique | 9,9 s | 24,7 s |
| … puis `format=nv12` | 10,1 s | 25,6 s |
| … puis `hwupload` | 11,3 s | 23,5 s |

Avec l'encodage `h264_vaapi`, il faut 23,7 s de processeur avec les tons, contre 12,7 s pour une simple conversion P010 vers NV12 par swscale.
- Le filtre prend à lui seul environ 21 s de processeur par minute de film, soit environ 10 ns par pixel sur un Zen 3 en AVX2.
- `perf` : 76 % dans `tonemap_rows_avx2` et 5 % dans `measure_slice`, sans instruction dominante (tables en `vpermps`, FMA, conversions). C'est du calcul déjà vectorisé : il n'y a plus grand-chose à gagner sans changer l'image.
- La conversion vers NV12 après le filtre ne coûte que 0,9 s par minute.

### Le Dolby Vision profil 5 sur les cartes, en CUDA et en Vulkan (2026-11-24)

C'était le dernier cas toujours laissé au processeur, et le plus lourd : du 4K à 60 i/s. Sur le portable, 30 s de « Mystery Box » DV5 vers 1080p coûtaient 58 s de processeur sur le chemin de l'AMD, et passaient tout juste en temps réel (1,26×).

**Ce qui a changé :**
- **La lecture du RPU** passe dans un en-tête commun, `filters/vf_tonemap_protoflix_dovi.h` (`DoviMap`, `tonemap_protoflix_dovi_map`). Les trois filtres calculent donc la même chose. Le filtre du processeur sort au bit près la même image qu'avant, vérifié par `framemd5` en DV5, HDR10 et DV8.
- **Les filtres CUDA et Vulkan** reçoivent la `DoviMap` de chaque image :
  - en CUDA, copiée dans l'ordre du flux ;
  - en Vulkan, dans un tampon de pool par image, donné à l'exécution qui le lit ;
  - le noyau refait la remise en forme du processeur, polynôme ou MMR par morceau de courbe, puis L'M'S', PQ et LMS vers BT.2020 ;
  - le pic est celui du RPU (niveau 1, lissé) : rien n'est mesuré sur la carte.
- **Le serveur** lit dans l'aide du filtre de la carte qu'il remet en forme le profil 5 (`Hardware.CardToneDoVi`), comme pour celui du processeur.

**L'image**, face au filtre du processeur, depuis la même image réduite (PSNR Y / U / V) :

| Moment | Vulkan (AMD) | CUDA (RTX) |
|---|---|---|
| 5 s | 49,4 / 50,2 / 51,6 dB | 49,4 / 51,4 / 52,8 dB |
| 30 s | 47,5 / 50,5 / 47,9 dB | 46,8 / 50,6 / 48,9 dB |
| 60 s | 48,9 / 50,4 / 45,8 dB | 48,9 / 50,5 / 45,9 dB |
| 85 s | 50,0 / 53,1 / 53,2 dB | 50,0 / 53,2 / 53,2 dB |

**La vitesse**, 30 s de DV5 4K60 vers 1080p, encodage vers `-f null` :

| | Tons sur le processeur | Sur la carte |
|---|---|---|
| AMD (VA-API, puis Vulkan) | 24,2 s, processeur 58 s | **19,0 s, processeur 2,7 s** |
| RTX | 10,4 s, processeur 47,7 s | **5,8 s, processeur 2,1 s** |

**Dans le serveur, confiné** (`banc_dv.py`, deux passages identiques, avant → après) :

| | Processeur sur 30 s | 30 premières secondes | Premier segment | Sauts |
|---|---|---|---|---|
| RTX | 43,6 → **2,4 s** | 7,8 → **4,8 s** | 2,6 → **0,8 s** | 1,2–1,4 → **0,85–1,07 s** |
| AMD | 54,9 → **3,6 s** | 22,0 → **17,4 s** | 1,8 → **1,5 s** | 1,8–2,4 → **1,5–2,0 s** |

- **Le premier passage** sur la RTX a mis 2,28 s à son premier segment : c'est le réveil de la carte (voir plus haut).
- **Sur l'iGPU AMD,** c'est désormais le décodage 4K60 qui limite.

### Les réductions d'image des cartes (2026-11-24)

**Le banc** (`bench/card-scalers.sh`) :
- chaque scène est décodée une fois, puis réduite par le processeur avec le Lanczos de zscale : c'est la référence ;
- les réducteurs des cartes sont comparés à cette référence, à la même taille (VMAF, PSNR Y) ;
- en SDR seulement, sans les tons ;
- 5 s par scène, 3 tailles.

| Réduction | Heart A | Heart C | Parfaits (1916×800 H.264) |
|---|---|---|---|
| zscale bicubique (processeur, serveur) | 98,5–99,1 | 99,3–99,9 | 99,0–99,1 |
| `scale_vaapi` (`hq` = `fast`) | 98,3–98,8 | 99,2–99,7 | 98,2–98,5 |
| `scale_cuda` par défaut (= bicubique, celui du serveur) | 95,8–96,2 | 96,7–98,3 | 96,6–96,7 |
| `scale_cuda` bilinéaire | 94,9–95,6 | 95,7–97,4 | 95,9–96,2 |
| `scale_cuda` Lanczos | **99,4–99,5** | **99,9–99,98** | **99,4** |
| `scale_vulkan` (bilinéaire) | 98,1–98,8 | 99,2–99,8 | **69,4–76,2** |

Ces chiffres sont des VMAF, sur trois tailles : 1920, 1280 et 854 de large. Le PSNR de toutes les réductions CUDA plafonne vers 47 dB : un petit écart constant, sans perte de détail.

**NVENC passe au Lanczos.** Le gain tient après l'encodage, mesuré après `h264_nvenc` p4 aux débits du serveur : 8 Mb/s en 1080p, 4 Mb/s en 720p, 1,5 Mb/s en 480p.

| Scène | Taille | Bicubique, VMAF moyen / 5 % pires | Lanczos |
|---|---|---|---|
| Heart A | 1920×800 | 94,3 / 91,9 | **96,8 / 94,9** |
| Heart A | 1280×534 | 94,5 / 91,7 | **97,1 / 94,9** |
| Heart A | 854×356 | 93,8 / 90,5 | **96,6 / 93,0** |
| Heart C | 1920×800 | 93,4 / 86,7 | **95,8 / 89,7** |
| Heart C | 1280×534 | 93,1 / 86,1 | **95,8 / 89,6** |
| Heart C | 854×356 | 91,5 / 85,3 | **94,4 / 87,9** |
| Interstellar HDR10, tons sur la carte | 1920×802 | 94,0 / 93,3 | **97,4 / 96,7** |
| Interstellar HDR10 | 1280×536 | 93,0 / 92,5 | **97,3 / 96,8** |
| Interstellar HDR10 | 854×358 | 92,0 / 91,0 | **97,1 / 96,0** |

- **La référence** de ce second tableau est un spline36, pour ne pas avantager le Lanczos. Avec une référence Lanczos, les écarts étaient les mêmes, à 0,3 point près.
- **Le coût :** 4 conversions HDR à la fois passent de 4,73 à 4,44 fois le temps réel chacune (−6 %). Une conversion seule ne change pas de vitesse mesurable.
- **Retenu :** `interp_algo=lanczos` partout où le serveur réduit sur une carte Nvidia (`nvidiaScale`).

**`scale_vulkan` faussait toute image dont la taille n'est pas alignée** : c'est Parfaits, 1916 de large.
- **La cause :** son shader rapporte le recadrage à la taille de l'image (`in->width`), mais l'échantillonneur lit en coordonnées de la texture, allouée à la taille alignée du décodeur. L'image sort étirée, décalée de 1,5 pixel sur Parfaits en 720p.
- **Correctif 0019 :** le recadrage est rapporté à la taille réelle de la texture (`textureSize`).

PSNR Y face à zscale spline36, 10 bits HEVC :

| Source → sortie | Avant | Correctif 0019 |
|---|---|---|
| 3840×1600 → 1920×800 | 57,9 dB | 57,9 dB |
| 3836×1596 → 1920×798 | 31,2 dB | **56,8 dB** |
| 3840×1596 → 1920×798 | 32,5 dB | **57,9 dB** |
| 3836×1600 → 1920×800 | 35,8 dB | **56,8 dB** |
| 3836×1600 → 1280×534 | 35,7 dB | **50,1 dB** |
| Parfaits 1916×800 → 1280×534 (H.264) | 38,8 dB | **55,9 dB** |

- **Pourquoi c'est important :** la chaîne Vulkan des tons HDR passe par `scale_vulkan`, et beaucoup de films 4K sont recadrés à des tailles non alignées. Le décodage Vulkan, lui, est exact au bit près.
- **Le correctif reste à proposer à FFmpeg.**

**La construction des paquets** (`deploy/package/ffmpeg.sh`, Docker Debian 12, 6 cœurs, 2026-11-24) passe, avec le Dolby Vision sur les cartes :
- en amd64, en 6 min 32 s ;
- en arm64, compilée de façon croisée, en 6 min 9 s. Le programme arm64 n'est pas lancé ici : les essais du démarrage du serveur le vérifient sur la machine. Les en-têtes Vulkan figurent parmi les sources livrées. Aucune bibliothèque Vulkan n'est emportée.

**Pas essayé :** Intel.
- Son pilote Vulkan décode et encode aussi, et l'essai du démarrage déciderait de même.
- Mais là où `tonemap_vaapi` fait les tons, le serveur le garde. Vulkan ne prend que les conversions dont les tons iraient sinon au processeur.

## Un premier segment d'1 s (2026-11-27)

**Le principe :** le lecteur montre l'image dès que le premier segment HLS est écrit. Avec des segments de 2 s, il faut d'abord produire ces 2 s, au démarrage comme après chaque saut. Le serveur demande donc :
- un premier segment d'1 s (`-hls_init_time 1`) ;
- des images-clés à 0 et 1 s, puis toutes les 2 s (`keyFrames`).

Les segments font alors 1, 1, puis 2 s : la grille de 2 s reste alignée.

**Le correctif 0020 :** FFmpeg n'applique `hls_init_time` qu'à une liste bornée (`hls_list_size` > 0), et le serveur écrit une liste EVENT sans limite. Le correctif termine le premier segment d'une liste sans limite à `hls_init_time`, puis revient à la grille de `hls_time`. Un FFmpeg sans le correctif fait des segments de 2 s comme avant.

**Mesures** (`bench/first-segment.sh`, OVH, 4 cœurs, conversion par le processeur 4K vers 1080p comme le serveur, trois passages à chaque fois, à 10 ms près) :

| Cas | Segments de 2 s | Premier segment d'1 s |
|---|---|---|
| Forrest HDR10, début | 1,24–1,32 s | **1,25–1,27 s** (correctif absent : sans effet) |
| Interstellar HDR10, début | 1,26 s | **0,83 s** |
| Interstellar HDR10, saut à 150 s | 1,65–1,66 s | **1,21–1,23 s** |
| Heart SDR, début | 1,37–1,38 s | **0,89–0,90 s** |
| Heart SDR, saut à 150 s | 1,80 s | **1,28–1,29 s** |

**Sur le Pixel 6**, par la puce : Interstellar 4K HDR10 vers 1080p, décodage MFC, tons et réduction par le G2D, encodage MFC à 8 Mb/s. FFmpeg arm64 des paquets, avec le correctif. Trois passages, le premier à froid :

| Cas | Segments de 2 s | Premier segment d'1 s |
|---|---|---|
| Début | 0,73–0,89 s | **0,55–0,62 s** |
| Saut à 30 min | 0,92–1,11 s | **0,69–0,74 s** |

**Deux conversions sur la puce à la fois**, comme pendant le compte à rebours qui prépare l'épisode suivant. L'épisode en cours (A) et le suivant (B), Interstellar 4K HDR10 avec la même chaîne :

| | Mesure |
|---|---|
| B seule, premier segment | 1,26–1,30 s |
| B à côté de A, premier segment | 2,14 s |
| A seule | 4× le temps réel |
| A pendant que B démarre | 1,6× le temps réel |

B démarre 0,9 s plus tard, mais pendant le compte à rebours de 5 s. A reste au-dessus du temps réel : l'épisode en cours ne s'arrête pas.

- **Le gain :**
  - sur le processeur d'OVH, de 0,43 à 0,51 s de moins avant la première image, au démarrage et à chaque saut ;
  - sur la puce du Pixel, environ 0,2 s, car elle encode bien plus vite.
- **Le coût :** une image-clé de plus à 1 s, et une requête de plus.
- **La ligne Forrest** a été mesurée avant le correctif : `hls_init_time` y est ignoré.

## Lire dans le navigateur : WebCodecs et WebGPU, prototype (2026-11-27)

**La question.** Une extension Chrome ne peut pas ajouter de codec : aucune API ne le permet depuis la fin de NPAPI, de PPAPI et de Native Client. Mais la page peut décoder elle-même :
- avec WebCodecs, par le décodeur matériel de la machine ;
- puis faire nos tons en WebGPU, pour lire sans conversion du serveur la 4K HDR10, et le Dolby Vision 5 qu'aucun navigateur ne lit.

Prototype : `bench/webcodecs/`.

**La machine :** le PC de développement.
- GTX 1080, pilote 32.0.15.8278, Ryzen 7 5700G ;
- Chrome 158 sous Windows, écran SDR ;
- extraits fMP4 de 20 s, copiés sans réencodage.

**1. Le décodage : aucun obstacle.** Toutes les images décodées puis jetées, `prefer-hardware` :

| Extrait | Codec | Images/s | Temps réel |
|---|---|---|---|
| Forrest 3840×1604 HDR10 | `hvc1.2.4.L150.90` | 292 | 12,2× |
| Interstellar 3840×2160 HDR10 | `hvc1.2.4.L150.90` | 238 | 9,9× |
| Heart 3840×1600 SDR | Main 8 bits | 262 | 10,9× |
| Mystery Box 3840×2160 60 i/s DV5 | `hvc1.2.4.L153.90` | 235 | 3,9× |

- **Première image** en 19 à 74 ms.
- **Aucun décodeur HEVC logiciel :** `prefer-software` est refusé. Sans HEVC matériel, rien.
- **Les images 10 bits ont `format: null`** : elles restent sur la carte, et `copyTo` est impossible. Les images 8 bits sortent en NV12.
- **Les couleurs :** Chrome lit bien PQ/BT.2020 en HDR10. Le DV5 est étiqueté BT.709 SDR, ce qui est faux : son image est en IPT.
- **Pas de remplacement :** un `colorSpace` donné au décodeur ne change pas l'étiquette des images.

**2. WebGPU ne donne pas les valeurs brutes.** `importExternalTexture` convertit l'image lui-même. Sur un point de Forrest à 92 nits, le modèle simple (PQ → nits/203 → BT.709 → sRGB) attendait 0,55, et WebGPU a donné 0,70 :
- **en HDR10,** Chrome applique sa propre conversion vers le SDR. Les valeurs sont comprimées sous 1 (0,698 à 0,760 quand le code passe de 458 à 529). Le PQ ne se retrouve pas ;
- **en DV5,** étiqueté SDR, WebGPU reçoit une image en **8 bits**, avec des valeurs multiples de 1/255. Tout ce qui sort de la gamme BT.709 est écrêté. Retrouver les codes IPT d'origine en inversant la matrice BT.709 se trompe de 1 à 4 codes en moyenne, et jusqu'à 43 ;
- **la conclusion :** rien, dans Chrome, ne donne les plans d'une image 10 bits décodée par la carte. Le DV5 ne peut pas être remis en forme dans le navigateur. Il reste au serveur, qui le fait désormais sur sa carte.

**3. Les tons de Chrome face aux nôtres**, même première image, écran SDR. Luminance moyenne sur 255 :

| Image | `<video>` de Chrome | Chrome par WebGPU | `tonemap_protoflix` (`peak=1000:dynamic=1`) |
|---|---|---|---|
| Interstellar | 40,5 | 108,9 (délavée) | 56,4 |
| Forrest | 40,8 | 130,4 (délavée) | 62,2 |

- **Par WebGPU,** l'image est délavée : laiteuse, sans contraste.
- **Par `<video>`,** Chrome fait de vrais tons, mais un tiers plus sombres que les nôtres : les costumes sombres de Forrest sont bouchés, alors que les nôtres gardent le détail dans les ombres. Le choix du site se confirme donc : le HDR10 n'est envoyé tel quel qu'à un écran HDR, et la conversion du serveur passe avant celle de Chrome sur un écran SDR.
- **La fluidité :** `<video>` lit la 4K HDR10 sans à-coup, 365 images en 15 s, 0 perdue.

**Ce qu'on en garde :**
- **Pas de lecteur WebCodecs + WebGPU dans le site :** il ne ferait ni mieux que le serveur pour les tons, ni le DV5.
- **Le son :** le décoder en WebAssembly (DTS, TrueHD, E-AC-3) reste faisable, mais le gain est petit. Le serveur ne fait alors que réencoder le son, ce qui coûte peu.
- **Piste possible :** une option « laisser le navigateur faire le HDR », pour un serveur chargé. L'image serait plus sombre, mais sans conversion.
- **Pour une application Windows (Store) :** Media Foundation et D3D11 donnent les surfaces décodées en 10 bits. Nos shaders (portés en HLSL) y feraient les tons et le DV5 sur la machine du client, ce que le navigateur ne permet pas.

## Veille de sécurité : dav1d 1.5.5, FFmpeg 9.0.3 en préparation (2026-11-27)

`watch.sh` signalait dav1d 1.5.5 et FFmpeg 9.1. Ce qu'on a regardé :

- **FFmpeg 9.0.2 porte déjà tous les CVE** listés par la page de sécurité de FFmpeg pour la branche 9.0 et pour master (CVE-2025-59733, 59734, 63757 ; CVE-2026-8461, 12706, 30997, 30998, 30999, 66038, 70629, 70631) : chaque commit de correction est un ancêtre de `n9.0.2`.
- **Mais la branche `release/9.0` a 1 004 commits depuis 9.0.2,** dont environ 200 touchent ce que nous livrons. Ce sont surtout des fichiers piégés rejetés :
  - `http` : CR et LF refusés dans le nom d'hôte et la cible CONNECT, cookies limités à leur domaine ;
  - `mov` : bornes des boîtes iloc, ipco et tfra ;
  - HEVC : tuiles que VAAPI ne peut pas tenir ;
  - sous-titres PGS ;
  - Matroska, MPEG-TS.
- **Son fichier `RELEASE` annonce 9.0.3 depuis ce matin,** mais l'archive signée n'est pas encore publiée.
- **Nos 20 correctifs s'appliquent sur la tête de `release/9.0`,** sauf deux morceaux de 0016 : FFmpeg y a retiré `input_reuse`. Le correctif a été repris pour la future 9.0.3. Il ne s'applique plus à 9.0.2 : il changera avec la base. Le correctif amont qui rendrait 0016 inutile (f6fa0d3fda) n'est que dans 9.1.
- **Les bibliothèques Debian jointes** (lame, numactl, libogg, libvorbis, x265, zimg) sont à jour, sans problème ouvert dans le suivi de sécurité de Debian pour bookworm. OpenSSL est celui du système.
- **Le chroot de construction n'a pas `bookworm-security`** dans ses sources : `watch.sh` n'y voit donc pas les mises à jour de sécurité. Les paquets (`deploy/package/ffmpeg.sh`) se construisent eux sur `debian:12-slim`, qui l'a.
- **`watch.sh` signale désormais la version annoncée par la branche** (« 9.0.3 en préparation »), quelques jours avant l'archive.

**dav1d 1.5.4 → 1.5.5.** Il corrige une lecture hors limites dans l'assembleur AVX-512 du filtre SGR en haute profondeur (l'AV1 10 bits sur un processeur AVX-512, comme le Xeon d'OVH), ainsi que des plantages et des fuites sur erreur. Les images décodées sont identiques au bit près (framemd5 des extraits AV1 10 bits Interstellar 1080p et 4K).

Vitesse sur OVH : Xeon E-2386G, 3 décodages de l'extrait de 10 s par mesure, 3 passes alternées, charge de fond de Klarvi de 1,6 environ :

| Extrait | Fils | dav1d 1.5.4 | dav1d 1.5.5 |
|---|---|---|---|
| 4K 10 bits | auto | 2,82 / 2,82 / 2,83 s | 2,81 / 2,80 / 2,84 s |
| 4K 10 bits | 4 | 3,52 / 3,49 / 3,47 s | 3,44 / 3,62 / 3,44 s |
| 1080p 10 bits | auto | 0,82 / 0,81 / 0,81 s | 0,80 / 0,80 / 0,80 s |
| 1080p 10 bits | 4 | 1,00 / 0,98 / 0,99 s | 1,00 / 0,96 / 0,97 s |

Même vitesse sur le Xeon, à 1 ou 2 % près, dans le bruit.

Sur le Pixel 6 (FFmpeg de `/opt/protoflix-test/ffmpeg` face au même avec dav1d 1.5.5, aucune lecture en cours, fils automatiques, un décodage par mesure, 6 passes alternées, temps triés) :

| Extrait | dav1d 1.5.4 | dav1d 1.5.5 |
|---|---|---|
| 4K 10 bits | 3,26 3,38 3,42 3,46 3,54 3,62 s | 3,35 3,38 3,39 3,40 3,41 3,51 s |
| 1080p 10 bits | 1,13 1,27 1,48 1,56 3,05 3,58 s | 1,18 1,24 2,96 3,29 3,32 3,57 s |

- **En 4K :** même vitesse (médiane 3,44 s contre 3,40 s).
- **En 1080p :** deux groupes, vers 1,2 s et vers 3,2 s, avec les deux versions. Le travail tombe selon les passes sur les gros ou les petits cœurs. Aucun écart entre les versions ne s'en dégage.
- **Images identiques au bit près** sur le Pixel aussi.
- **Déploiement :** le FFmpeg du Pixel n'est pas remplacé pour dav1d seul, car la lecture hors limites corrigée ne touche que l'AVX-512. dav1d 1.5.5 partira avec FFmpeg 9.0.3.

## La tête de `release/9.0` sans attendre l'archive de 9.0.3 (2026-11-27)

Le choix de l'utilisateur : prendre les corrections tout de suite, plutôt que d'attendre l'archive signée.

**La source.** Le commit `76c070aa057b590b75343e848f8b98b03c496572`, tête de `release/9.0` le 2026-11-27 (le même sur GitHub et sur code.ffmpeg.org) :
- l'archive vient de la forge de FFmpeg (`code.ffmpeg.org/FFmpeg/FFmpeg/archive/<commit>.tar.gz`). Deux téléchargements ont donné la même somme, qui est épinglée ;
- ses 10 426 fichiers ont été vérifiés un à un : chacun a la même empreinte git que l'arbre du commit ;
- **il n'y a pas de signature :** FFmpeg ne signe que ses archives de version ;
- la version s'annonce `9.0.3-dev-76c070a-protoflix`, par un fichier `VERSION` que `build.sh` écrit. Sans lui, un arbre git prend le nom de `RELEASE`, soit 9.0.3, ce qui serait faux ;
- `watch.sh` compte ce commit comme 9.0.3 et dira quand l'archive signée sortira.

**Le 0016 repris** pour cette base : il s'applique avec nos 19 autres correctifs, sans décalage.

**Les sources livrées.** `build.sh` écrit la liste des archives qu'il a prises (`SOURCES`), et les paquets (`deploy/package/ffmpeg.sh`) copient celles-là. Ils copiaient jusque-là tout ce qui était en cache, y compris les anciennes versions, et une source en `.tar.gz` leur aurait échappé.

**Les mêmes images.** Les sorties de 9.0.2 et de la branche, mêmes correctifs, comparées par framemd5 dans le chroot d'OVH :

| Essai | Résultat |
|---|---|
| Décodage H.264 (Tulsa), HEVC 10 bits (Forrest), HEVC 8 bits (Heart), DV5 (Mystery Box), AV1 4K | identique |
| Son DTS, E-AC-3, AAC décodé | identique |
| Saut à 300 s (H.264) et à 120 s (HEVC), correctif 0015 | identique |
| `tonemap_protoflix` HDR10 (`dynamic=1`) et DV5 | identique |
| x264 veryfast, 4 fils | identique |
| Encodeur AAC | identique avec `+bitexact`. Sans lui, 4 paquets sur 939 diffèrent, un tous les 256 : FFmpeg y inscrit son nom de version (Lavc63.1.102 → 63.1.103) |
| HLS fMP4 EVENT, `hls_init_time 1` (correctif 0020) | mêmes durées (1,001 / 1,001 / 2,002 s…), 11 segments. Les fichiers ne diffèrent que par ce nom de version et par le son |

Sur le Pixel 6, aucune lecture en cours, Forrest Gump 4K HDR10 à 600 s :

| Essai | Résultat |
|---|---|
| Décodage logiciel, décodage par le MFC, `scale_g2d` | identique |
| `tonemap_protoflix` en NEON | identique |
| AAC (`+bitexact`) | identique |
| Chaîne du serveur : MFC → `scale_g2d` (1920×802, bt2390) → `h264_v4l2m2m` 6 Mb/s, 10 s | mêmes 240 images, mêmes 7 381 559 octets, même framemd5. 2,52 / 2,51 s avec 9.0.2, 2,55 / 2,53 s avec la branche |

L'avertissement Matroska « Unsupported encoding type » ne sort plus avec la branche. L'erreur du MFC au premier paquet après un saut (« capture: driver decode error ») sort avec les deux.

**La vitesse sur OVH** (Xeon E-2386G, 5 passes alternées, temps triés) :

| Essai | 9.0.2 | Branche |
|---|---|---|
| Décodage HEVC 8 bits 4K, 20 s | 3,31 3,33 3,33 3,33 3,36 s | 3,33 3,35 3,38 3,38 3,41 s |
| Forrest 4K HDR10 → 1080p, `tonemap_protoflix`, sans encodage, 10 s | 2,241 2,245 2,249 2,262 2,274 s | 2,219 2,239 2,252 2,255 2,303 s |
| La même chose avec x264 veryfast, 8 fils | 7,91 9,89 14,75 16,97 18,69 s | 14,53 14,57 15,88 22,43 23,57 s |

- **Même vitesse** pour le décodage, la réduction et les tons.
- **La chaîne avec x264 ne se mesure pas ce soir :** elle varie du simple au triple avec les deux versions, et le temps processeur lui-même aussi (de 39 à 70 s). Le Xeon est partagé avec Klarvi, et ses fils se disputent avec les nôtres. x264 est le même commit dans les deux versions, et ses images sont identiques.

**Sur le Pixel depuis le 2026-11-28 à 03:55** (accord de l'utilisateur) : `/opt/protoflix-test/ffmpeg` est cette construction, échangée par deux renommages, sans redémarrage. L'ancien dossier (9.0.2) est `ffmpeg.avant-9.0.3dev`. Vérifié sous `protoflix-media` : `-version`, `scale_g2d`, `tonemap_protoflix`, `h264_v4l2m2m` (2 s de mire en 720p, 10,2×), https.

`bundle.sh` lisait la version d'une construction croisée avec un motif qui refusait `-dev-<commit>` : la première ligne de `BUNDLED.txt` restait vide (« FFmpeg:  for aarch64-linux-gnu »). Corrigé. Celle du Pixel a été complétée à la main.

## FFmpeg 9.1 à l'essai : un meilleur AAC (2026-11-28)

FFmpeg 9.1 est sorti le 2026-11-20 (archive signée, clé de FFmpeg vérifiée). Ce qui nous concerne :
- **L'encodeur AAC est très retravaillé.** Il a une nouvelle méthode, `nmr` (noise-to-mask ratio, treillis des facteurs d'échelle), qui devient celle par défaut.
- **Le correctif de l'HLS en EVENT** y est : notre correctif 0016 n'a plus lieu d'être.

Construit à côté de la version installée, dans le chroot d'OVH et pour le Pixel, sans rien remplacer. Copie d'essai dans le scratchpad, hors du dépôt.

**Ce qu'il a fallu adapter :**
- **0012** (le dma-buf du G2D) : 9.1 ajoute deux types de données annexes en fin de liste. Notre type passe après eux.
- **0016** : retiré.
- **`components.sh`** : le démultiplexeur `asf_o` n'existe plus, `asf` reste. La construction refusait le nom inconnu, comme prévu.
- **`tonemap_protoflix_vulkan`** : l'API Vulkan interne de FFmpeg a changé.
  - Les tampons des pools sont des AVRefStruct : `ff_vk_exec_move_dep_refstruct` remplace `ff_vk_exec_add_dep_buf`.
  - `ff_vk_exec_discard` remplace `ff_vk_exec_discard_deps`. Elle ne doit servir qu'à une exécution démarrée et pas encore soumise : le filtre démarre donc l'exécution lui-même avant tout ce qui peut échouer, et ne l'abandonne plus après un échec de la soumission.
- Les autres 18 correctifs et le filtre CUDA passent tels quels.
- Le dossier pour amd64 fait 61 Mo au lieu de 57, celui pour arm64 37 Mo au lieu de 35.

**Les images, contre notre 9.0.3-dev-76c070a (framemd5) :**

| Essai | Résultat |
|---|---|
| OVH : décodage H.264, HEVC 8 et 10 bits, DV5, AV1 ; DTS et AAC ; sauts à 300 et 120 s ; x264 | identique |
| OVH : `tonemap_protoflix` (HDR10 en 4K, en P010) | identique |
| OVH : `tonemap_protoflix_vulkan` sur lavapipe (le Vulkan logiciel de Mesa 22.3, installé dans le chroot pour l'essai), HDR10 et DV5, sans réduction | identique |
| OVH : réduction 4K → 1080p par swscale | différente : PSNR 59,9 dB (Y 64,2). Invisible : c'est le réducteur de FFmpeg qui a changé, pas notre filtre |
| OVH : décodage E-AC-3 | différent : l'écart culmine à −98 dBFS (−120 dB en moyenne), pour un son à −33 dB. Un arrondi |
| OVH : HLS | mêmes durées (1,001, 1,001, 2,002…), 11 segments. Les octets diffèrent par l'AAC |
| Pixel : décodage logiciel, MFC, `scale_g2d` (1920×802, bt2390), tons en NEON | identique, 3 fois de suite |
| Pixel : chaîne du serveur MFC → `scale_g2d` → `h264_v4l2m2m` 6 Mb/s, 10 s | mêmes 240 images (même framemd5), 7 383 789 octets au lieu de 7 383 788. 2,60 / 2,58 s contre 2,56 / 2,59 s |

Un premier essai sur le Pixel annonçait des différences au MFC : le banc hachait aussi les messages d'erreur (« capture: driver decode error »), qui contiennent des adresses mémoire. Sans eux, tout est identique.

**L'AAC, noté par ViSQOL** (5 extraits de 15 s, comme à l'étape E). La référence est cette fois le mélange stéréo du serveur lui-même (Lo/Ro et limiteur, `aresample` puis `alimiter`), gardé en flottants. Les versions essayées encodent seulement ; le décodage et les conversions passent par la version complète 8.1.3 d'OVH, la même pour tous. Taille : le fichier de 15 s, en octets.

| Extrait | 9.0 `twoloop` 192 (aujourd'hui) | 9.1 `twoloop` 192 | 9.1 `nmr` 192 | 9.1 `nmr` 160 | 9.1 `nmr` 128 | 9.0 `twoloop` 128 |
|---|---|---|---|---|---|---|
| Forrest, bus | 4,686 (373 059) | 4,704 (391 976) | **4,708** (364 901) | 4,703 | 4,680 | 4,624 |
| Heart, eau | 4,622 (372 167) | 4,639 (403 574) | **4,635** (364 138) | 4,580 | 4,433 | 4,463 |
| Heart, feu | 4,629 (374 837) | 4,638 (415 009) | **4,636** (364 574) | 4,492 | 4,303 | 4,374 |
| Interstellar, couloir | 4,655 (368 374) | 4,658 (388 469) | **4,679** (364 982) | 4,652 | 4,634 | 4,572 |
| Interstellar, dialogue | 4,684 (377 515) | 4,687 (377 128) | **4,714** (365 041) | 4,708 | 4,701 | 4,596 |

`nmr` à la vitesse 2 et 4 (`-aac_nmr_speed`) : à 0,008 au plus de la vitesse 0 (4,706, 4,632, 4,636, 4,666, 4,712 en vitesse 2 ; 4,705, 4,630, 4,628, 4,672, 4,710 en vitesse 4).

- **`nmr` à 192 kb/s bat le réglage d'aujourd'hui sur les 5 extraits**, de +0,007 à +0,030, et tient son débit : 194,6 kb/s pour 192 demandés, contre 196 à 201 kb/s pour `twoloop` en 9.0.
- **`twoloop` en 9.1 dépasse son débit** : jusqu'à 221 kb/s pour 192 demandés (Heart, feu). Ses notes montent d'autant, mais ce débit compte contre la limite du client.
- **Baisser le débit coûte toujours sur Heart :** `nmr` à 160 kb/s rejoint le réglage d'aujourd'hui sur les dialogues, mais perd 0,04 et 0,14 sur les deux scènes de Heart. Le débit reste à 192 kb/s.
- **Le serveur passe `-aac_coder twoloop`** (étape E, où c'était la méthode par défaut) : il se priverait du gain. Il suffit de ne plus rien passer, et chaque FFmpeg prend sa méthode par défaut : `twoloop` jusqu'en 9.0, `nmr` en 9.1.

**La vitesse de l'AAC** (192 kb/s, un fil, 3 passes, temps réel de l'encodage seul) :

| Machine | 9.0 `twoloop` | 9.1 `twoloop` | 9.1 `nmr` | 9.1 `nmr` vitesse 4 |
|---|---|---|---|---|
| OVH, Xeon E-2386G, cœur 4 (75 s de son, les 5 extraits) | 1,449 1,446 1,435 s | 1,93 1,90 1,91 s | 1,218 1,230 1,230 s | 0,984 0,991 1,007 s |
| Pixel, cœur 7 (X1), 60 s de Forrest | 2,065 2,067 2,066 s | 2,265 2,263 2,262 s | 2,043 2,038 2,045 s | 1,441 1,445 1,440 s |
| Pixel, cœur 4 (A76) | 2,896 2,879 2,886 s | 3,190 3,194 3,193 s | 2,752 2,746 2,755 s | 2,028 2,027 2,025 s |
| Pixel, cœur 0 (A55) | 11,53 11,50 11,57 s | 13,01 12,96 12,92 s | 10,65 10,60 10,61 s | 7,98 7,97 7,99 s |

`nmr` est aussi rapide ou plus rapide que le réglage d'aujourd'hui, partout : même sur un petit cœur du Pixel, 60 s de son passent en 10,6 s.

**En 5.1 à 384 kb/s** (la sortie 5.1 du serveur) : les mêmes extraits, gardés en 5.1. Chaque canal est noté à part sauf le LFE (avant gauche, avant droite, centre, arrière gauche, arrière droite), puis les cinq notes sont moyennées. Temps : un fil, sur OVH.

| Extrait | 9.0 `twoloop` | 9.1 `nmr` |
|---|---|---|
| Forrest, bus | 4,611 (4,469 4,500 4,623 4,732 4,732), 726 011 o, 705 ms | **4,708** (4,693 4,690 4,693 4,732 4,732), 725 730 o, 639 ms |
| Heart, eau | 4,559 (4,538 4,513 4,506 4,617 4,621), 726 061 o, 635 ms | **4,602** (4,603 4,530 4,521 4,670 4,687), 725 413 o, 642 ms |
| Heart, feu | 4,411 (4,426 4,348 4,503 4,370 4,409), 727 319 o, 615 ms | **4,499** (4,534 4,392 4,431 4,565 4,571), 725 518 o, 629 ms |
| Interstellar, couloir | 4,618 (4,518 4,506 4,641 4,725 4,702), 724 605 o, 812 ms | **4,679** (4,642 4,614 4,688 4,726 4,725), 725 620 o, 652 ms |
| Interstellar, dialogue | 4,664 (4,510 4,656 4,689 4,731 4,732), 724 595 o, 791 ms | **4,706** (4,653 4,702 4,711 4,731 4,732), 725 848 o, 644 ms |

- **`nmr` gagne nettement en 5.1 :** de +0,04 à +0,10, à taille égale.
- **Il ne perd que sur un canal :** le centre de la scène du feu, 4,431 contre 4,503.

**Fait le 2026-11-28 avec l'accord de l'utilisateur** (c4f80c8) :
- **La base :** 9.1.
- **Le serveur :** il ne passe plus `-aac_coder twoloop`, et chaque FFmpeg prend sa méthode par défaut.
- **Les décodeurs des applications (ADR 0042) :** reconstruits en 9.1 sur OVH. Leurs tailles : arm64 4 694 528 octets, armv7 4 042 276, x86_64 5 074 032. Ils sont posés dans `apps/ffmpeg-audio/out`, qui n'est pas suivi par git.
- **Sur la TV de référence (KONKA/HYUNDAI, Realtek), app 0.2.7, le 2026-11-28 vers 7 h 37, en muet :** Interstellar (DTS 5.1) est décodé par FFmpeg 9.1 dans l'app : piste de sortie PCM 16 bits, 5.1 (masque 0x3F), 48 kHz, aucun décodeur audio de la TV ouvert, 0 sous-alimentation. L'AC3 (Imitation Game) reste au décodeur de la TV, l'Opus de la musique au décodeur d'Android. TrueHD, MPEG-2 et H.264 10 bits pas essayés : aucun fichier TrueHD sur le Pixel.
- **Sur le Pixel 9 Pro, app mobile debug du 2026-11-28 08:12 (167d9b7, même `libffmpegJNI.so` arm64 que ci-dessus), vers 8 h 15, en muet :** quatre extraits de 30 s faits par le FFmpeg complet 8.1.3 d'OVH, posés le temps de l'essai dans « Ma bibliothèque » du compte Admin de test, puis retirés. Le serveur les donne tous en lecture directe (`direct_play`, fichier copié), et chacun va au bout (29,99 à 30,02 s) sans erreur ni repli `TooSlow` :

  | Extrait | Ce que décode l'app | Ce que décode Android |
  |---|---|---|
  | H.264 1080p + TrueHD 5.1 (Matroska) | le TrueHD, aucun décodeur de son d'Android ouvert | l'image (`c2.exynos.h264.decoder`) |
  | H.264 1080p + DTS 5.1, 1,5 Mb/s (Matroska) | le DTS : piste de sortie PCM 16 bits, 5.1 (masque 0x3F), 48 kHz | l'image (`c2.exynos.h264.decoder`) |
  | MPEG-2 576p 6 Mb/s + AC-3 (MPEG-TS) | l'image MPEG-2 (aucun décodeur vidéo d'Android ouvert) | l'AC-3 (`c2.dolby.eac3.decoder.ac3`) |
  | H.264 10 bits 1080p + AAC (Matroska) | l'image 10 bits (aucun décodeur vidéo d'Android ouvert) | l'AAC (`c2.android.aac.decoder`) |

  Avant cela, l'app plantait à chaque lecture (`getBackBufferDurationUs not implemented`) : la délégation Kotlin `by` de `StartHold` (f18cc0a) ne transmettait pas les méthodes par défaut de `LoadControl`. Rien à voir avec FFmpeg ; corrigé par la session mobile (167d9b7).
- **Les tests :** ceux de `internal/transcoding/...` passent. Trois échouaient déjà sur HEAD avec le FFmpeg de ce PC : `TestPreviewsOfAnUnreadableFileAreNotAskedAgain`, `TestExtractSubtitleRefusals` et `TestToneTableInAConversion`.
- **Sur le Pixel depuis le 2026-11-28 à 07:52** (accord de l'utilisateur) : `/opt/protoflix-test/ffmpeg` est 9.1, échangé par deux renommages, sans redémarrage, aucune lecture en cours. L'ancien dossier (9.0.3-dev-76c070a) est `ffmpeg.avant-9.1`. Vérifié sous `protoflix-media` : `-version`, `scale_g2d`, `tonemap_protoflix`, `h264_v4l2m2m` et `hevc_v4l2m2m` présents, 2 s de mire 720p encodées par le MFC, 3 s d'AAC encodées, `nmr` méthode par défaut. Le serveur installé (05:22) passe encore `-aac_coder twoloop` : le Pixel garde l'ancienne méthode AAC jusqu'au prochain serveur. À 07:53, le serveur ae2d3bf l'a remplacé (accord de l'utilisateur) : il ne passe plus `-aac_coder`, donc le Pixel encode en `nmr`.

## Un banc pour d'autres machines (2026-11-28)

Pour mesurer des processeurs que nous n'avons pas (Intel N100, AMD Zen 4 et Zen 5 à AVX-512), sur les machines d'un collègue de l'utilisateur : un Intel N100 et un mini PC Ryzen 7840HS (Radeon 780M) sous Linux, un Ryzen 9 9000 X3D sous Windows (WSL 2, processeur seul).

**Le kit** (`bench/kit`) : `assembler.sh` fait `protoflix-banc.tar.gz` (321 Mo), à décompresser et lancer (`./lancer.sh`, `LISEZMOI.txt` pour le collègue, `WINDOWS.txt` pour WSL). Il n'installe rien et n'envoie rien ; les mesures vont dans un fichier à renvoyer. Il contient :
- notre FFmpeg 9.1 pour amd64 (`out-91-amd64`) ;
- `banc.test`, construit depuis `server/internal/transcoding/ffmpeg/banc_test.go` : la détection du serveur sur la machine (`Engine.Hardware`), puis sa décision (`playback.Decide`, profil `web-chromium@1`, 1080p puis 720p) et les arguments de son moteur, chronométrés jusqu'au bout. Avec la carte, puis processeur seul ;
- quatre mires de 30 s avec du grain, faites par le FFmpeg complet d'OVH, sans aucun film : 4K HEVC Main 10 HDR10 (PQ, BT.2020, mastering 1000 nits, E-AC-3 5.1), 4K HEVC Main 10 HLG (AAC stéréo), 4K HEVC 8 bits (AC-3 5.1), 1080p H.264 (DTS 5.1). Pas d'AV1 : ce FFmpeg complet n'a pas d'encodeur AV1 logiciel. Le HDR10 et le HLG ont été remuxés avec `-color_trc` et `-color_primaries` : sans, le Matroska ne les portait pas et le serveur les aurait pris pour du SDR.

Le script mesure aussi :
- le décodage seul ;
- le filtre de tons sur 480 images 1080p en mémoire (sans SIMD, AVX2, AVX-512, lectures groupées ou non, 1 fil et tous) ;
- l'AAC `nmr` face à `twoloop` ;
- sur un processeur à AVX-512 : x264 avec et sans (`-x264-params asm=<liste sans AVX512>`, les fils du serveur), et FFmpeg lui-même avec et sans (`-cpuflags -avx512-avx512icl`, décodage HEVC 4K et réduction) ;
- s'il y a une carte, `tonemap_protoflix_vulkan` face au processeur (PSNR et temps) ;
- chaque conversion du serveur deux fois, et la fréquence des cœurs avant et après ;
- plusieurs spectateurs : la conversion HDR10 4K vers 1080p lancée 1, 2, 3, 4… fois ensemble (`BANC_PARALLEL`), jusqu'à ce que la plus lente passe sous le temps réel.

**Essai du kit sur OVH**, Xeon E-2386G limité à 2 cœurs (`taskset -c 4-5`, Klarvi à côté), donc pas une mesure de cette machine entière :

| Mesure | Temps |
|---|---|
| Décodage seul, 30 s : H.264 1080p / HEVC 4K 10 bits / HEVC 4K 8 bits | 2,99 / 7,87 / 5,76 s |
| Tons, 480 images, 1 fil : sans SIMD / AVX2 / AVX2 lectures groupées / AVX-512 / AVX-512 lectures groupées | 12,44 / 3,35 / 4,80 / 2,74 / 2,54 s |
| Tons, 480 images, 2 fils : AVX2 / AVX2 groupées / AVX-512 / AVX-512 groupées | 1,97 / 2,76 / 1,69 / 1,56 s |
| AAC 30 s 5.1 vers stéréo 192 kb/s, 1 cœur : `nmr` / `twoloop` | 0,46 / 0,65 s |
| Conversion du serveur, HDR10 4K vers 1080p (x264, `tonemap_protoflix`) | 25,5 s, 1,18× |
| HDR10 4K vers 720p / HEVC 4K SDR vers 1080p / vers 720p | 2,21× / 2,58× / 2,65× |
| H.264 1080p DTS vers 720p | 3,11× (en 1080p, l'image est copiée, seul le son est converti) |

Sur ce Xeon, touché par Downfall, les lectures groupées coûtent 43 % en AVX2 et font gagner 7 % en AVX-512. C'est ce que le N100 et les Ryzen diront ailleurs.

Second passage du kit complet, mêmes 2 cœurs, 2026-11-28 vers 10 h :
- **x264 1080p veryfast sur 2 fils :** 10,47 s avec AVX-512, 11,46 s en AVX2 seul (−9 %).
- **FFmpeg lui-même (décodage HEVC 4K et réduction) :** 9,56 s avec et sans AVX-512, aucun gain.
- **HLG 4K vers 1080p :** 1,53× puis 1,39× ; vers 720p 2,15×.
- **Les deux passages de HDR10 4K vers 1080p** donnent 1,16× puis 1,67× : OVH n'est pas fiable pour la vitesse, avec Klarvi à côté (voir plus haut). Sur une machine au calme, les deux passages devraient concorder.
- **Deux spectateurs sur 2 cœurs :** 0,28× chacun, contre 1,58× seul. Les fils du serveur (x264 sur 2, décodage et filtres en plus) se marchent dessus quand deux conversions se partagent 2 cœurs : ce test n'a de sens que sur une machine entière.

## Le portable, le N100 et Docker face à Jellyfin et Emby (2026-11-28)

> **Attention, mesures client faussées** (constaté le 2026-11-28 au soir). Les extraits de 2 min (`banc-films`) avaient été découpés en flux depuis le Pixel, et leur conteneur annonçait la durée du film entier : 8 528 s pour Forrest. Conséquences :
> - les « sauts » tombaient au-delà de la fin de l'extrait, pour les trois serveurs ;
> - ProtoFlix déduisait un débit d'origine minuscule et encodait à 1 Mb/s.
>
> Les colonnes premier, t30, cpu30 et sauts des tableaux `banc_portable.py` qui suivent, portable et N100, ne comparent donc pas à armes égales. Les extraits sont refaits (`-map 0 -c copy`, durées de 121 à 129 s), et les mesures reprises plus bas, dans « N100, extraits corrigés ». Les mesures FFmpeg seules (kit, `gap.sh`, `vklp.sh`, qualité face à libplacebo) ne sont pas touchées.

Le même script de client (`banc_portable.py`) pour les trois serveurs : un navigateur qui ne lit que H.264 et AAC jusqu'en 1080p. Chaque 4K est donc convertie. Pour chaque extrait de 2 min, cache de pages vidé :
- **premier :** de la demande à la fin du premier segment ;
- **t30 :** les 30 premières secondes de vidéo, demandées à la suite aussi vite que servies ;
- **cpu30 :** les secondes de processeur du service, FFmpeg compris, pendant t30 ;
- **sauts :** la moyenne de trois sauts, à 30, 50 et 70 %.

Moyenne de deux passages. Extraits : Parfaits 1080p H.264, Heart 4K SDR, Interstellar et Forrest 4K HDR10. ProtoFlix construit sur d906ba9d, notre FFmpeg 9.1.

### Le portable (Ryzen 5 5600H, RTX 3050, Ubuntu 26.04 live), en natif

| | premier (s) | t30 (s) | cpu30 (s) |
|---|---|---|---|
| ProtoFlix, RTX | 0,21 à 1,92 | 1,12 à 1,92 | 0,6 à 2,2 |
| Jellyfin 12.4, RTX | 0,57 à 3,13 | 0,51 à 1,38 | 0,7 à 1,6 |
| ProtoFlix, Radeon (VA-API, tons Vulkan) | 0,21 à 0,58 | 1,10 à 7,01 | 1,3 à 5,3 |
| Jellyfin, Radeon | 1080p seul ; les trois 4K en erreur 500 | | |
| ProtoFlix, processeur seul | 0,21 à 1,32 | 1,10 à 13,80 | 1,3 à 110 |
| Jellyfin, processeur seul | 0,60 à 3,47 | 0,52 à 10,76 | 0,8 à 122 |
| Emby 4.10.2, processeur seul | 0,49 à 1,97 | 0,79 à 9,62 | 1,0 à 100 |

- **ProtoFlix démarre plus vite partout.** Son premier segment est de 1,5 à 3 fois plus rapide que celui de Jellyfin.
- **En débit pur (t30), Jellyfin sert plus vite sur le processeur seul et sur la RTX.** ProtoFlix encode plus lentement et mieux : preset et débit plus hauts. Lire à 1× n'en demande pas tant, mais c'est à regarder.
- **Sur la Radeon, Jellyfin échoue sur les 4K** : son filtre de tons OpenCL n'a pas d'OpenCL Mesa, comme le 2026-11-23.

### Docker face au natif, sur le même portable

Notre binaire monté dans l'image `protoflix:local` (Debian 13), carte AMD donnée par `--device /dev/dri`. CPU compté sur le cgroup du conteneur.
- **Processeur seul :** à 1 % du natif sur les quatre extraits (t30 11,06 contre 10,93 s pour Forrest).
- **Radeon, image sans Vulkan :** la détection ne trouve pas `tone_filter_vulkan`, et les tons HDR passent au processeur. cpu30 13,1 s au lieu de 1,9 s pour Forrest, 23,1 s au lieu de 5,3 s pour Interstellar.
- **Radeon, image avec `libvulkan1` et `mesa-vulkan-drivers`** (+105 Mo, 602 → 707 Mo) : exactement le natif (1,9 et 5,4 s). C'est fait dans `deploy/docker/Dockerfile` (c0060e99).
- La RTX n'est pas essayée sous Docker : il faudrait le NVIDIA Container Toolkit sur la clé.

### L'Intel N100 d'un collègue (Ubuntu 26.04, 4 cœurs, iHD 26.1, noyau 7.0)

Le kit complet, au calme :
- **Décodage seul, 30 s :** H.264 1080p 2,48 s, HEVC 4K 10 bits 7,40 s, HEVC 4K 8 bits 5,49 s.
- **Filtre de tons du processeur, 480 images :** sans SIMD 14,64 s, AVX2 9,83 s sur 1 fil, 3,33 s sur 4. Les lectures groupées coûtent 3 % : le N100 n'est pas touché par Downfall, mais elles n'y gagnent rien non plus.
- **AAC, 30 s de 5.1 :** nmr 0,70 s, twoloop 1,01 s.
- **Avec la carte :** HDR10 4K → 1080p 4,5×, SDR 4K 4,9×, H.264 → 720p 10,6×. Le HLG passe ses tons au processeur : 2,2×.
- **Processeur seul :** HDR10 4K → 1080p 2,2×, HLG 2,1×, SDR 2,5×. La détection plafonne à 720p au premier passage et à 1080p au second : elle est à la limite.
- **Plusieurs spectateurs, HDR10 4K → 1080p :** avec la carte, 4 ensemble à 1,16× chacun, 5 à 0,93×. Processeur seul, 1 à 1,57×, 2 à 0,83×.
- **Vulkan (après `mesa-vulkan-drivers`) :** notre filtre donne la même image que le processeur (PSNR 82 dB). Sur 48 images, il prend 0,84 à 0,99 s contre 0,40 s : l'envoi à la carte domine.

**Le HDR10 sortait noir.** Sur ce N100, `tonemap_vaapi` réussit mais rend chaque image noire : luminance moyenne 16, 6 Ko pour 2 s à 12 Mb/s. La détection ne vérifiait que la réussite de la commande, et le serveur y choisissait cette chaîne. Les 4,5× du kit plus haut sont ceux d'une image noire.
- **Correction (c0060e99) :** la détection rapatrie l'image de ses tons et exige une luminance moyenne au-dessus de 32. Sinon, les tons vont au processeur.
- **Sur le N100 :** HDR10 4K → 1080p à 2,28×, image juste.
- **Sur l'UHD 750 d'OVH :** `tonemap_vaapi` reste choisi (5,8×).

**Une chaîne de tons Vulkan pour Intel**, à l'essai, avec `hwmap` ajouté à notre FFmpeg (c0060e99) :
- **Vulkan de bout en bout :** le pilote ANV de Mesa n'ouvre son décodage et son encodage vidéo qu'avec `ANV_DEBUG=video-decode,video-encode`. Son encodeur n'accepte alors que la qualité constante (CQP), pas le débit cible du serveur : inutilisable.
- **VA-API → Vulkan → VA-API par `hwmap` :** sur le N100, l'image revenue à VA-API est fausse (PSNR 31 dB face au processeur, à chaque essai). Sur la Radeon, elle rate 1 à 5 images sur 480, un essai sur deux. À écarter.
- **VA-API → `hwmap` vers Vulkan → tons → `hwdownload` → `hwupload` VA-API → `h264_vaapi` :** sur le N100, Forrest 20 s en 6,1 s (3,3×), 3,9 s de processeur, PSNR 42,6 dB face au processeur, jamais sous 42, sur trois essais. C'est la chaîne à mettre dans le serveur pour Intel : plus rapide que le processeur (2,28×), avec notre courbe, et pour le HLG aussi.
- Sur la Radeon, Vulkan de bout en bout reste meilleur (44,6 dB, 4,1 s contre 4,6 s pour la chaîne mixte).

**Face à Jellyfin et Emby sur le N100.** Ils tournent sans root, en services de l'utilisateur. Le compte ne peut pas cacher la carte à un serveur : ProtoFlix n'y est mesuré qu'avec la carte, et son processeur seul vient du kit.

| | premier (s) | t30 (s) | cpu30 (s) |
|---|---|---|---|
| ProtoFlix, carte, détection corrigée | 0,31 à 0,74 | 1,64 à 12,77 | 1,9 à 29,9 |
| Jellyfin, QSV basse conso., OpenCL Intel | 0,79 à 1,54 | 0,89 à 5,12 | 1,4 à 8,1 |
| Jellyfin, processeur seul | 0,66 à 4,83 | 0,81 à 17,48 | 1,1 à 68,5 |
| Emby, processeur seul | 0,71 à 2,58 | 1,23 à 15,82 | 1,5 à 59,4 (Forrest : un passage en erreur 500) |

- **Jellyfin sur Intel** a demandé de compléter son installation sans root. Son FFmpeg complet vient du `.deb` `jellyfin-ffmpeg8`, avec ses bibliothèques Ubuntu et le runtime OpenCL d'Intel, décompressés dans le compte. Il faut aussi l'encodeur basse consommation, comme le conseille son guide pour le N100. Sans OpenCL, chaque conversion en carte échoue au démarrage.
- **Son HDR10 en QSV passe aussi par `tonemap_vaapi`,** et sort noir ici (luminance 16). Mais il a chargé l'iHD 26.1 du système, pas l'iHD 26.3.5 de son paquet, que je n'ai pas pu lui faire prendre sans root. Ses 3,77 s de t30 sur Forrest sont donc ceux d'une image noire, et on ne sait pas si son vrai paquet en sort une.
- **ProtoFlix sur HDR10, avec la détection corrigée :** les tons passent au processeur. t30 10,2 s sur Forrest et 12,8 s sur Interstellar, contre 5,0 et 5,9 s avec l'image noire. La chaîne Vulkan pour Intel ci-dessus devrait ramener ces temps vers la moitié.
- **Sur le SDR 4K (Heart),** ProtoFlix sert en 3,83 s et Jellyfin en QSV en 3,23 s. Le premier segment de ProtoFlix est trois fois plus rapide : 0,31 contre 1,04 s.

### La chaîne Vulkan pour Intel, dans le serveur (2026-11-28)

`Hardware.ToneFilterVulkanVAAPI`, essayé au démarrage seulement là où Vulkan de bout en bout ne passe pas :
- VA-API décode et réduit en 10 bits ;
- `hwmap` passe l'image à Vulkan, où `tonemap_protoflix_vulkan` fait les tons ;
- `hwdownload` puis `hwupload` rendent l'image à VA-API, qui l'encode.

L'essai de démarrage vérifie aussi que l'image sortie n'est pas noire. Il faut un FFmpeg avec `hwmap` : avec celui déjà livré, la détection retombe sur les tons du processeur, comme avant.

Mesures avec notre FFmpeg 9.1 et `hwmap` (`out-91h-amd64`), 30 s par extrait, deux passages :

| | HDR10 4K → 1080p | HDR10 → 720p | HLG 4K → 1080p | HLG → 720p |
|---|---|---|---|---|
| N100, avant (tons sur le processeur) | 2,28× | | 2,17× | 3,86× |
| N100, chaîne Vulkan | **3,82×** | **5,81×** | **3,28×** | **5,74×** |
| UHD 750 d'OVH, avant | 5,79× (`tonemap_vaapi`) | | 1,39 à 1,53× | |
| UHD 750 d'OVH, chaîne Vulkan pour le HLG | 5,85× (`tonemap_vaapi`, gardé) | | **3,09×** | |

**L'image :** même encodeur et même débit (h264_vaapi, 12 Mb/s), 10 s, face à notre filtre sur le processeur en pleine définition :

| | tons Vulkan | tons processeur |
|---|---|---|
| Mire HDR10 | 23,371 dB | 23,372 dB |
| Mire HLG | 23,981 dB | 23,981 dB |
| Interstellar | 39,994 dB | 39,995 dB |

Identique à 0,001 dB près. Les mires sont basses parce que leur bruit ne passe pas à 12 Mb/s, pour l'une comme pour l'autre chaîne.

### N100 : plusieurs spectateurs avec la chaîne Vulkan, et le pilote Intel (2026-11-28)

**Plusieurs spectateurs, 4K → 1080p, chaîne VA-API → Vulkan → VA-API :**
- HDR10 : n=1 3,79×, n=2 2,31×, n=3 1,52×, n=4 1,15×, n=5 0,93× ;
- HLG : n=1 3,31×, n=2 2,30×, n=3 1,55×, n=4 1,17×, n=5 0,93×.

C'est la même capacité que l'ancienne chaîne `tonemap_vaapi` (4 à 1,16×), mais avec une image juste. Le moteur vidéo de la carte est la limite, pas les tons.

**Le pilote Intel est en cause.** L'iHD 26.1.2 d'Ubuntu 26.04 rend `tonemap_vaapi` noir et ne propose pas le décodage AV1 de la puce. L'iHD 26.3.5 que Jellyfin livre fait les deux. Essai : notre FFmpeg avec la libva 2.24.1 de Debian et ce pilote, chargés par `LD_LIBRARY_PATH` et `LIBVA_DRIVERS_PATH`. La libva de Jellyfin, elle, ne cherche les pilotes que dans son propre dossier d'installation.
- **`tonemap_vaapi` :** luminance moyenne 60, au lieu de 16 (noir).
- **AV1 4K 10 bits, 10 s (Interstellar) :** la carte décode en 0,92 s, avec 0,3 s de processeur. dav1d sur 4 cœurs met 3,03 s, avec 7,0 s de processeur.
- **Ce que livrent les autres :** Jellyfin, dans `jellyfin-ffmpeg8` (222 Mo), iHD, i965, radeonsi, libva et QSV ; l'OpenCL d'Intel reste au système, et sans lui, chaque conversion en carte échoue. Emby (917 Mo) livre tout, sa libc et l'OpenCL d'Intel compris. Notre FFmpeg pèse 61 Mo, sans aucun pilote.

### N100 : l'encodeur basse consommation, et ce que coûtent nos tons sur sa carte (2026-11-28, soir)

Toujours notre FFmpeg avec `hwmap`, la libva 2.24.1 et l'iHD 26.3.5. Forrest 4K HDR10, 30 s, réduit en 1920×802, tout sur la carte.

**Où va le temps, chaîne `tonemap_vaapi` :**

| | |
|---|---|
| Décodage seul | 13,2× |
| + réduction | 12,7× |
| + `tonemap_vaapi` | 9,3× |
| + alignement à 16 (816 puis 802, comme le serveur) | 8,0× |
| + H.264 encodeur complet (par défaut dans FFmpeg) | 3,9× |
| + H.264 **encodeur basse consommation** (`-low_power 1`) | **6,5×** |

L'encodeur complet calcule sur les mêmes cœurs graphiques que les tons. Le basse consommation (VDEnc) a son propre bloc : c'est lui que Jellyfin prend sur le N100.

**Plusieurs spectateurs, même chaîne, 12 Mb/s :**
- **basse consommation :** n=1 6,01×, n=2 3,25×, n=3 2,20×, n=4 1,65×, n=5 1,32×, **n=6 1,10×**, n=7 0,95× ;
- **complet :** n=1 3,90×, n=2 2,26×, n=3 1,48×, **n=4 1,11×**, n=5 0,88×.

**L'image des deux encodeurs à débit égal,** 15 s en 1080p à partir des mêmes images sans perte :

| | H.264 8 Mb/s | H.264 12 Mb/s | HEVC 6 Mb/s |
|---|---|---|---|
| Interstellar, basse consommation | 42,90 dB, SSIM 0,9908 | 43,00 dB, 0,9914 | 43,17 dB, 0,9929 |
| Interstellar, complet | 43,09 dB, 0,9926 | 43,19 dB, 0,9932 | 43,13 dB, 0,9926 |
| Heart (grain), basse consommation | 27,12 dB, 0,9025 | 27,17 dB, 0,9111 | 27,11 dB, 0,8996 |
| Heart, complet | 27,13 dB, 0,9037 | 27,18 dB, 0,9113 | 27,13 dB, 0,9022 |

Environ 0,2 dB de moins pour l'encodeur basse consommation, et le HEVC à 6 Mb/s vaut le H.264 à 12. Le serveur prend maintenant le basse consommation là où la carte l'accepte au débit cible (`Hardware.LowPower`, `LowPowerHEVC`).

**Notre courbe sur la carte, avec l'encodeur basse consommation :**
- `tonemap_vaapi` (la courbe d'Intel) : 6,18× ;
- notre filtre Vulkan, retour par la mémoire : 3,11× (3,17× sans le pic par scène) ;
- notre filtre sur le processeur, 4 cœurs : 2,82×.

Le coût de notre chaîne Vulkan, pas à pas :
- réduction et passage à Vulkan : 10,6× ;
- + notre filtre : **5,0×** ;
- + retour en mémoire en NV12 : 3,7×.

Pour comparer, VA-API rapatrie lui-même une image réduite à 8,1× en NV12 et 6,2× en P010. Le filtre lit 6 tables au hasard par pixel, dans 600 Ko : rapide sur Nvidia, cher sur les 24 cœurs du N100. Les tables PQ et gamma sont remplacées par leur calcul (`tonemap_protoflix_map.comp.glsl`) : à mesurer.

**Le pilote Intel 26.3.5 sur le N100** propose aussi :
- le décodage MPEG-2, VC-1, VP8, VP9 et AV1 ;
- l'encodage VP9, en basse consommation seulement, mais pas l'encodage AV1 ;
- `deinterlace_vaapi`.

Le serveur ne décode encore sur la carte que H.264, HEVC et maintenant AV1. Notre FFmpeg n'a pas `overlay_vaapi`, qui incrusterait les sous-titres sur la carte.

### N100 : notre courbe sur la carte sans copie, face à Jellyfin (2026-11-28, nuit)

**Le shader allégé.** Les tables PQ (8 193 valeurs) et gamma (65 537) sont remplacées par leur calcul (`tonemap_protoflix_map.comp.glsl`) :
- notre filtre seul passe de 5,0× à **6,8×** ;
- la chaîne avec copie, de 3,1× à **4,6×**.

**Le pic mesuré sans attendre la carte :** chaque image prend la mesure de la précédente, deux tampons alternés (`vf_tonemap_protoflix_vulkan.c`). Le gain est faible, 4,56× → 4,64×, et l'image reste celle du processeur à 49 à 51 dB, minimum 48,6, sans écart aux changements de plan.

**Sans la copie (`vaapi_out=1`).** Notre filtre prend ses images de sortie dans un lot VA-API vu par Vulkan, et `hwmap=derive_device=vaapi` rend à l'encodeur ces mêmes surfaces. Trois écueils, réglés en chemin :
- le périphérique Vulkan du filtre n'existe qu'après la configuration standard : on la garde et on ne remplace que le lot de sortie ;
- un lot Vulkan dérivé de VA-API n'a pas les fonctions de verrouillage d'image : on en donne de vides ;
- le passage de VA-API à Vulkan demande l'accès lecture-écriture, pas le « direct ».

Forrest 4K HDR10 → 1080p, 30 s, encodeur basse consommation à 12 Mb/s :

| | Vitesse | PSNR face à notre filtre processeur |
|---|---|---|
| `tonemap_vaapi` d'Intel | 6,04× | 27,4 dB |
| Notre filtre Vulkan, avec copie | 4,66× | 39,6 dB |
| **Notre filtre Vulkan, sans copie** | **6,22×** | **39,6 dB** (identique au bit près) |

Le 30-11, ces 39,6 dB n'ont pas été retrouvés : la même mesure refaite donne 46,80 dB, et avant encodage le filtre Vulkan est identique au filtre processeur à 0,01 dB près (« Les tons dans l'unité de libplacebo », plus bas).

**Qui est le plus proche de libplacebo** (Hable, pic mesuré, 8 s par scène, PSNR Y) :

| Scène | `tonemap_vaapi` (Jellyfin sur la carte) | `tonemapx` (Jellyfin processeur) | **ProtoFlix** |
|---|---|---|---|
| Forrest, 30 s | 28,7 dB | 36,7 | **47,1** |
| Forrest, 80 s | 27,9 | 35,9 | **45,6** |
| Interstellar, 15 s | 32,7 | 34,3 | **36,5** |
| Interstellar, 70 s | 34,6 | **37,6** | 33,0 |

Luminance moyenne, pour Forrest à 30 s : libplacebo 64,9 ; Intel 56,2, trop sombre ; Jellyfin processeur 61,7 ; ProtoFlix 65,6.

**Le serveur sur le N100** : notre FFmpeg avec son pilote (ADR 0054), l'encodeur basse consommation, et notre courbe sur la carte sans copie. Elle est préférée à `tonemap_vaapi` là où elle marche. Même client `banc_portable.py`, deux passages, face à Jellyfin 12.4 en QSV avec son pilote 26.3.5 et à Emby 4.10.2 sur le processeur :

| | premier (s) | t30 (s) | cpu30 (s) | sauts (s) |
|---|---|---|---|---|
| **ProtoFlix**, Forrest 4K HDR10 | **0,47** | 4,20 | **3,5** | 1,81 |
| Jellyfin, Forrest | 1,24 | **3,60** | 4,9 | **1,15** |
| Emby (processeur), Forrest | 1,81 | 10,81 | 39,9 | 3,19 |
| **ProtoFlix**, Interstellar 4K HDR10 | **0,52** | 5,60 | **7,5** | 1,07 |
| Jellyfin, Interstellar | 1,56 | **4,80** | 8,3 | **0,87** |
| Emby, Interstellar | 2,10 | 13,07 | 49,8 | 1,03 |
| **ProtoFlix**, Heart 4K SDR | **0,32** | 3,83 | **4,5** | 1,52 |
| Jellyfin, Heart | 1,05 | **3,25** | 5,0 | **1,08** |
| Emby, Heart | 2,58 | 15,82 | 59,4 | 1,27 |
| **ProtoFlix**, Parfaits 1080p (vidéo copiée, son converti) | **0,32** | 1,61 | 1,9 | 0,50 |
| Jellyfin, Parfaits | 0,91 | **0,79** | **1,3** | **0,46** |
| Emby, Parfaits | 0,71 | 1,23 | 1,5 | 0,44 |

- **ProtoFlix gagne** sur le premier segment (2 à 3 fois plus tôt), sur le processeur pour la 4K et sur l'image : la courbe, et le son 5.1 entier en AAC 6 canaux.
- **Jellyfin gagne encore** sur le débit brut (t30 14 à 15 % plus court en 4K) et sur les sauts en 4K (0,9 à 1,2 s contre 1,1 à 1,8 s).
- **Le démarrage de FFmpeg n'y est pour rien :** 0,55 s pour la première seconde de film avec nos tons comme avec ceux d'Intel, 0,46 s sans tons. L'ouverture de VA-API et Vulkan prend 0,05 s.
- **Mires du kit avec ce serveur :** HDR10 4,55× (les tons d'Intel donnaient 4,52×), HLG 4,10× au lieu de 3,28×, SDR 4,89×.

### N100, extraits corrigés : face à Jellyfin et Emby (2026-11-28, nuit)

Mêmes conditions que plus haut, mais avec les extraits refaits (durées justes) et des données neuves pour les trois serveurs. ProtoFlix sur d87d812c, avec notre FFmpeg 9.1 et son pilote Intel (`out-91l`) ; Jellyfin 12.4 en QSV, avec son FFmpeg 8.1.3 complet et son pilote 26.3.5 ; Emby 4.10.2 sur le processeur, sans abonnement. Deux passages.

| | premier (s) | t30 (s) | cpu30 (s) | saut (s) |
|---|---|---|---|---|
| **ProtoFlix**, Forrest 4K HDR10 | **0,47** | 4,21 | **3,6** | **0,57** |
| Jellyfin QSV, Forrest | 1,21 | **3,60** | 4,8 | 2,77 |
| Jellyfin processeur, Forrest | 3,85 | 14,45 | 56,9 | 10,75 |
| Emby processeur, Forrest | 1,79 | 11,19 | 42,0 | 8,25 |
| **ProtoFlix**, Interstellar 4K HDR10 | **0,54** | 5,57 | **7,9** | **0,62** |
| Jellyfin QSV, Interstellar | 1,50 | **4,83** | 8,3 | 3,39 |
| Emby, Interstellar | 2,09 | 13,39 | 52,0 | 8,55 |
| **ProtoFlix**, Heart 4K SDR | **0,32** | 3,83 | **4,6** | **0,34** |
| Jellyfin QSV, Heart | 1,02 | **3,23** | 5,0 | 2,33 |
| Emby, Heart | 2,55 | 15,86 | 60,3 | 10,63 |
| **ProtoFlix**, Parfaits 1080p (son seul converti) | **0,32** | 1,64 | 1,9 | **0,34** |
| Jellyfin QSV, Parfaits | 0,80 | **0,82** | **1,5** | 0,70 |
| Emby, Parfaits | 0,70 | 1,25 | 1,5 | 1,12 |

**Ce que chaque serveur envoie** (30 premières secondes ; référence libplacebo pour le HDR, la source réduite au lanczos pour le SDR). Mesuré le 28-11 avec d87d812c, **avant le changement d'unité des tons** (« Les tons dans l'unité de libplacebo », 30-11) : les dB de Forrest et d'Interstellar ne valent que pour l'ancienne courbe, et n'ont pas été remesurés depuis.

| | ProtoFlix | Jellyfin QSV |
|---|---|---|
| Forrest (source 3,5 Mb/s) | **37,4 dB, SSIM 0,973, 4,0 Mb/s** | 26,2 dB, SSIM 0,894, 9,1 Mb/s |
| Interstellar (source 5,4 Mb/s) | **34,3 dB, SSIM 0,980, 5,9 Mb/s** | 31,0 dB, SSIM 0,976, 9,9 Mb/s |
| Heart (source 15,6 Mb/s) | 40,5 dB, SSIM 0,977, 12,8 Mb/s | 40,5 dB, SSIM 0,976, 12,7 Mb/s |

ProtoFlix règle sa vidéo au plus au débit de la source, puisque monter n'ajouterait rien. Ce débit est celui du fichier entier, son compris (3,5 et 5,4 Mb/s), car le Matroska ne donne pas celui de la vidéo seule. Les débits du tableau sont ceux du flux servi : le son s'y ajoute (copié sur Forrest, AAC 5.1 à 640 kb/s sur Interstellar), d'où 4,0 et 5,9 Mb/s. Jellyfin envoie 2,5 fois la source sur Forrest.

**Le débit brut (t30), où Jellyfin mène encore en 4K : son t30 est 13 à 16 % plus court que le nôtre.** Ce n'est plus notre chaîne : sur Forrest à 4 Mb/s, l'encodeur basse consommation, `h264_vaapi` :

| | Vitesse |
|---|---|
| Nos tons, pic par scène | 6,48× |
| Nos tons, pic fixe | 6,93× |
| `tonemap_vaapi` d'Intel | 5,77× |
| Aucun ton, la limite de la carte | 6,44× |

Les réglages de l'encodeur (`-compression_level` 1, 4 ou 7, `-async_depth 4`) ne changent rien : 5,86 à 6,50×, même image.

**L'écart de t30, trouvé (2026-11-28, nuit).** Il tient d'abord à la mesure : t30 part du premier segment reçu. Jellyfin met 1,2 s à le livrer, nous 0,5 s, et il a donc déjà converti davantage quand le chronomètre démarre. Depuis la demande (premier + t30), 30 s de film sont disponibles :

| | ProtoFlix | Jellyfin QSV |
|---|---|---|
| Forrest 4K HDR10 | **4,68 s** | 4,81 s |
| Interstellar 4K HDR10 | **6,11 s** | 6,33 s |
| Heart 4K SDR | **4,15 s** | 4,25 s |
| Parfaits 1080p, son seul converti | 1,96 s | **1,62 s** |

FFmpeg seul, 30 s de Forrest vers HLS :
- **Commande du serveur ProtoFlix :** 4,61 s.
- **Mêmes réglages, aucun effet :** sans `-readrate` 4,59 s ; sortie `-f null` 4,58 s ; segments TS de 3 s 4,60 s ; `-extra_hw_frames 24` 4,62 s ; `-g 48` 4,61 s ; sans le son 4,61 s ; 8 Mb/s 4,59 s ; `-threads 1` 4,60 s ; `-filter_threads 1` 4,57 s ; `-bf 0` et `-compression_level 7` 4,66 s (aucune image B dans tous les cas).
- **Commande de Jellyfin :** 4,35 s.

Avec le FFmpeg de Jellyfin et la même chaîne (`tonemap_vaapi`), seul l'encodeur changeant :

| | Durée |
|---|---|
| `h264_qsv`, basse consommation, `-preset veryfast` | 4,30 s |
| `h264_qsv`, `-preset medium` | 4,68 s |
| `h264_vaapi`, basse consommation | 4,54 s |
| Sans encodage | 3,09 s |

Les 5 à 7 % qui restent viennent de QSV (oneVPL), qui pilote le même bloc VDEnc un peu plus efficacement en « veryfast ». Notre FFmpeg le livre désormais (libvpl et le runtime `libmfx-gen` d'Intel, ADR 0054) : mesures dans « N100 : QSV dans notre FFmpeg », plus bas.

**Parfaits** (vidéo copiée, AC-3 5.1 converti), 30 s de son sur un cœur :

| | Durée |
|---|---|
| Notre `aac` `nmr`, 6 canaux à 384 kb/s | 1,76 s |
| Notre `aac` `twoloop` | 4,16 s |
| Notre `aac` `fast` | 0,87 s |
| `libfdk_aac` de Jellyfin, 6 canaux à 640 kb/s | 1,06 s |
| Décodage AC-3 seul | 0,13 s |

`libfdk_aac` n'est pas compatible avec la GPL et ne peut pas entrer dans notre FFmpeg. Le nôtre tourne à 17 fois le temps réel.

**Plusieurs spectateurs, chaîne finale :**
- 4K HDR10 → 1080p, 4 Mb/s, nos tons sur la carte : n=1 6,50×, n=2 3,41×, n=3 2,28×, n=4 1,71×, **n=5 1,34×, n=6 1,11×**, n=7 0,96× ;
- 4K SDR → 1080p, 12 Mb/s : 7,15× ; 3,50× ; 2,35× ; 1,78× ; **1,41× ; 1,16×** ; 0,99× ;
- 1080p H.264 → 720p, 4 Mb/s : 13,54× seul, **10 à 1,42× chacun**.

Le serveur accepte maintenant 5 conversions à la fois sur une carte qui a l'encodeur basse consommation (`vaapiMaxEncodesLowPower`), 4 sinon. Le nombre total de lectures suit : 5 + 2.

**L'entrelacé sur la carte** (`deinterlace_vaapi=rate=frame:auto=1`, `Hardware.DeinterlaceCard`). Extrait 1080i H.264 de 20 s, fait depuis Heart progressif, qui sert de référence :

| | Vitesse | Processeur | PSNR |
|---|---|---|---|
| **Carte** (décodage, désentrelacement, réduction 720p, encodage) | **9,06×** | **2,0 s** | 28,69 dB |
| Avant : `bwdif` sur le processeur | 5,54× | 11,1 s | 28,69 dB |

**MPEG-2 et VP9 décodés par la carte** (échantillons embarqués, comme l'AV1) :
- MPEG-2 576i (DVD) → 720p : 15,4×, au lieu de 13,9× avec le décodage et `bwdif` sur le processeur ;
- VP9 1080p → 720p : 13,7×, au lieu de 2,2× sur le processeur seul.

### N100 : QSV dans notre FFmpeg (2026-11-28, nuit)

Notre FFmpeg 9.1 avec libvpl 2.17.0 et `vpl-gpu-rt` 26.3.5 (`out-91q`, 114 Mo contre 104 sans QSV : `libmfx-gen` 10 Mo, libvpl 0,4 Mo). Seul l'encodage passe à QSV : décodage, réduction et tons restent à VA-API et Vulkan, puis `hwmap=derive_device=qsv`. `h264_qsv` basse consommation, `-preset veryfast`, `-maxrate` au débit + 1 (VBR), `-forced_idr 1`.

**Après notre filtre sans copie,** `hwmap` refuse les surfaces : « Unsupported formats for hwmap: from vulkan (vaapi) to qsv ». Celles que notre filtre écrit (`vaapi_out`) gardent les images Vulkan derrière celles de VA-API. `hwmap=derive_device=qsv` directement depuis Vulkan rate aussi (`-38`), et `mode=read` ne change rien. Ce qui marche : passer par `scale_vaapi=format=nv12` (corrigé le 2026-11-30 : à taille et format égaux, il ne copie rien, il fixe seulement le format VA-API du lien ; `format=vaapi` le remplace, voir « N100 : la chaîne Intel sur la carte, profilée »), qui rend des surfaces propres à VA-API, avant `hwmap` vers QSV (`qsvFiltersFor`, `qsv.go`). La détection du serveur essaie cette chaîne au démarrage et laisse VA-API si elle rate.

Forrest 4K HDR10 → 1080p à 4 Mb/s, et Heart 4K SDR → 1080p, 30 s, meilleur de trois :

| | `h264_vaapi` | `h264_qsv` |
|---|---|---|
| Nos tons sur la carte, sans copie | 4,63 s (6,49×) | 4,67 s (6,43×), avec la copie |
| `tonemap_vaapi` d'Intel | 4,48 s (6,70×) | 4,50 s (6,66×) |
| SDR 4K, réduction seule | 4,12 s (7,28×) | **3,78 s (7,94×)** |

Image (nos tons, face au filtre du processeur) : 38,35 dB à 4 081 kb/s en VA-API, 38,36 dB à 4 039 kb/s en QSV.

Seul, QSV ne gagne qu'en SDR (+9 %). À plusieurs, il gagne partout, chaque conversion :

| Spectateurs | HDR10 VA-API | HDR10 QSV | SDR VA-API | SDR QSV |
|---|---|---|---|---|
| 4 | | 1,86× | | |
| 5 | 1,40× | **1,49×** | | |
| 6 | 1,16× | **1,24×** | 1,20× | **1,30×** |
| 7 | 1,00× | **1,06×** | 1,01× | **1,10×** |
| 8 | | 0,93× | 0,90× | 0,96× |

Avec QSV, le N100 tient 7 conversions 4K → 1080p au-dessus du temps réel, contre 6 avec VA-API. Le serveur en garde 5 à la fois (`vaapiMaxEncodesLowPower`) : la marge reste pour les sauts et les sous-titres.

**Le Dolby Vision 5 en bloc uniforme : plus lent, écarté.** Les coefficients de remise en forme passaient d'un tampon de stockage à un bloc uniforme, que les cartes Intel lisent par leur cache de constantes. Sur le N100, DV5 4K, 20 s, meilleur de trois, même image au bit près (PSNR infini entre les deux) :

| | Tampon de stockage (gardé) | Bloc uniforme |
|---|---|---|
| → 1080p | **13,75 s (1,45×)** | 15,74 s (1,27×) |
| → 2160p | **32,18 s (0,62×)** | 40,16 s (0,50×) |

Chaque pixel choisit son morceau de courbe : les lectures divergent entre voies, ce que le cache de constantes sert une à une. Le changement est retiré.

**Le banc lançait ses conversions sans les variables des pilotes.** `banc_test.go` démarrait FFmpeg avec l'environnement de l'utilisateur, sans `LIBVA_DRIVERS_PATH` ni `ONEVPL_SEARCH_PATH` : la détection voyait notre pilote et QSV, mais les conversions du banc prenaient l'iHD 26.1 d'Ubuntu, et QSV ne trouvait pas son runtime (« Error creating a MFX session: -9 »). Les lectures du serveur n'étaient pas touchées : elles passent par `environment()`. Le banc fait de même maintenant. Ses passages précédents sur le N100 tournaient donc sur le pilote d'Ubuntu ; les mesures FFmpeg seules (`qsvtest2.sh`, `vaviewers.sh`, `dvtest.sh`) avaient leurs variables.

**Toutes les chaînes du serveur avec QSV** (banc corrigé, `out-91q`, 1080p à 12 Mb/s, son converti compris, un passage). Détection : notre pilote, basse consommation en H.264 et HEVC, QSV, notre filtre sur la carte sans copie, désentrelacement sur la carte, 5 conversions à la fois.

| Extrait | Avant (`h264_vaapi`, pilote d'Ubuntu) | QSV, notre pilote |
|---|---|---|
| DV5 4K | 1,51× | 1,46× |
| HDR10 4K | 4,55× | **4,82×** |
| HLG 4K | 4,27× | **4,91×** |
| 1080i H.264 (désentrelacé) | 7,03× | **7,81×** |
| MPEG-2 576i | 14,5× | 14,0× |
| SDR 4K | 4,88× | **5,23×** |

Le H.264 1080p (seul le DTS est converti) et le VP9 (seulement remis dans un autre conteneur) ne passent pas par l'encodeur.

**La version 0.1.0 sur le N100** (`protoflix-0.1.0-linux-amd64.tar.gz` tel qu'il sera publié, commit f65d6c2a, son FFmpeg et son pilote, service sans confinement faute de root). Même client `banc_portable.py`, un passage, face aux mesures de Jellyfin QSV plus haut :

| | premier (s) | t30 (s) | depuis la demande (s) | saut (s) | Jellyfin, depuis la demande (s) |
|---|---|---|---|---|---|
| Forrest 4K HDR10 | **0,42** | 4,33 | **4,75** | 0,49 à 0,64 | 4,81 |
| Interstellar 4K HDR10 | **0,52** | 4,97 | **5,49** | 0,58 | 6,33 |
| Heart 4K SDR | **0,32** | 3,43 | **3,75** | 0,32 | 4,25 |
| Parfaits 1080p (son seul) | **0,28** | 1,69 | 1,97 | 0,33 | **1,62** |

Avec QSV, 30 s de film sont prêtes plus tôt que chez Jellyfin sur les trois films 4K, et chaque saut reste sous 0,65 s (Jellyfin : 0,70 à 3,39 s). Seul Parfaits, où seul le son est converti, reste derrière : notre `aac` à 640 kb/s contre `libfdk_aac`, qui ne peut pas entrer dans un FFmpeg GPL.

### Le portable sur le processeur seul : la 0.1.0 face à Jellyfin et Emby (2026-11-29)

Ryzen 5 5600H (6 cœurs, 12 fils), Ubuntu 26.04 live, cartes cachées aux trois serveurs (`InaccessiblePaths`). Jellyfin 12.4 et Emby 4.10.2 par leurs paquets, ProtoFlix 0.1.0 par son archive publiée. `banc_portable.py`, extraits de 2 min recopiés avant (`-map 0 -c copy` : ils gardaient la durée du film entier, 8528 s pour Forrest), bibliothèques relues. Deux passages, moyenne ; le saut est le pire des trois.

| Extrait | Premier segment PF · JF · Emby | 30 premières s PF · JF · Emby | Processeur PF · JF · Emby | Pire saut PF · JF · Emby |
|---|---|---|---|---|
| Parfaits, 1080p, son AC-3 5.1 converti | **0,22** · 0,58 · 0,49 s | 1,16 · **0,50** · 0,83 s | 1,3 · 0,9 · 1,0 s | **0,28** · 0,61 · 0,96 s |
| Heart, 4K SDR | **1,00** · 2,08 · 1,26 s | 10,2 · 6,1 · **6,1** s | 96 · 68 · 61 s | **1,09** · 5,6 · 5,3 s |
| Interstellar, 4K HDR10 | **1,16** · 2,95 · 1,59 s | 12,1 · 8,6 · **7,7** s | 102 · 97 · 76 s | **1,57** · 7,4 · 6,5 s |
| Forrest, 4K HDR10 | **1,02** · 2,27 · 1,19 s | 10,0 · 7,0 · **6,1** s | 83 · 77 · 61 s | **1,66** · 7,1 · 6,1 s |

ProtoFlix démarre 2 à 3 fois plus vite et saute 4 à 5 fois plus vite. Mais une fois lancé, il met 40 à 70 % de temps en plus que Jellyfin à servir les 30 premières secondes, et le temps total jusqu'aux 30 s est plus long (Heart : 11,2 s contre 8,2 s). Emby ne mappe pas les tons HDR.

**D'où vient l'écart :** la commande de ProtoFlix refaite à la main, vidéo seule, 30 s de Heart, chaque passe après une passe d'échauffement :

| Commande | Durée |
|---|---|
| ProtoFlix 0.1.0 tel quel (CRF 15, `subme=4`, 6 fils) | 13,95 s |
| … 12 fils | 12,40 s |
| … fils au choix d'x264 | 12,29 s |
| … `subme=1`, 6 fils | 9,45 s |
| … `scale` (swscale) au lieu de `zscale` | 14,07 s |
| Décodage et réduction seuls, sans encodage | 5,56 s |
| Les réglages x264 de Jellyfin (CRF 23, `subme=0`, `me_range=16`, `rc_lookahead=10`), notre FFmpeg | 7,82 s |
| Jellyfin, son FFmpeg, sa commande | 8,10 s |

- **L'écart vient entièrement des réglages d'x264.** Avec ceux de Jellyfin, notre FFmpeg va même un peu plus vite que le sien. Ni les tons, ni la réduction, ni le décodage n'y sont pour quelque chose.
- **`subme=4` coûte 4,5 s sur 14** : c'est le choix de qualité de l'étape D.
- **6 fils au lieu de 12 coûtent 11 %** sur ce Ryzen. La limite protège le Xeon d'OVH de l'effondrement d'x264 (plus haut), que les Ryzen ne connaissent pas.
- **Le son seul :** Jellyfin encode avec `libfdk_aac`. Son FFmpeg est construit avec `--enable-gpl --enable-libfdk-aac` (`-buildconf` sur ce portable). C'est l'objet de l'ADR 0055.

**Les fils d'x264, changés (2026-11-29, l'accord de l'utilisateur) :** un fil par cœur sur Intel, ce qui ne change rien sur le Xeon d'OVH (6), et tous les fils ailleurs, 16 au plus. Avant, c'était la moitié des fils, 8 au plus. Sur ce portable, x264 passe de 6 à 12 fils. Le même banc, serveur de l'arbre de travail, FFmpeg de la 0.1.0, deux passages :

| Extrait | 30 premières s, 0.1.0 (6 fils) | 12 fils |
|---|---|---|
| Heart, 4K SDR | 10,2 s | **9,8 s** |
| Interstellar, 4K HDR10 | 12,1 s | **11,3 s** |
| Forrest, 4K HDR10 | 10,0 s | **9,2 s** |

Démarrage, sauts et son seul ne changent pas. Le gain, 4 à 8 %, est plus faible qu'en vidéo seule : le serveur convertit aussi le son. Reste à vérifier sur le N100, sur le processeur, où x264 passe de 2 fils à 4 (4 cœurs, sans hyperthreading).

**Le réglage plus léger d'x264 quand plusieurs conversions tournent (2026-11-29, l'accord de l'utilisateur) :** seule sur le processeur, une conversion garde `subme=4`. À côté d'une autre, elle prend le premier réglage plus rapide (`subme` de `veryfast`, le 2). 60 s de Heart, 4K SDR vers 1080p, 12 fils chacune, sur ce portable :

| À la fois | `subme=4` | réglage plus léger |
|---|---|---|
| 1 | 2,49 fois le temps réel | 2,86 |
| 2 | 1,26 fois chacune | **1,46** |
| 3 | 0,83 fois chacune | 0,96 |

Le réglage plus léger gagne 15 %. Deux conversions 4K tiennent largement le temps réel ; trois, ni l'un ni l'autre.

**Où passe le temps avant x264** (30 s de 4K, tous les fils, meilleur de trois) : le décodage HEVC prend 4,6 s, la réduction en 1080p 0,9 s de plus (zscale ; swscale 0,6 s), les tons 0,5 s de plus. Le décodage pèse le plus.

**L'AAC de Fraunhofer, dans `protoflix-fdk-aac` (ADR 0055) :** notre FFmpeg avec `fdk_aac_ext`, construit par `deploy/package/ffmpeg.sh` (Debian 12, 45 min, dont le pilote Intel). 30 s de Parfaits, AC-3 5.1 vers AAC 5.1 à 640 kb/s, un cœur : `aac` (`nmr`) 1,31 s, **`fdk_aac_ext` 0,80 s**. Dans le serveur (arbre de travail, 12 fils, deux passages) :

| Extrait | Premier segment, `aac` · Fraunhofer · Jellyfin | 30 premières s, `aac` · Fraunhofer · Jellyfin |
|---|---|---|
| Parfaits (son seul) | 0,22 · **0,17** · 0,58 s | 1,16 · 0,70 · **0,50** s |
| Heart, 4K SDR | 0,94 · 0,97 · 2,08 s | 9,8 · 9,7 · 6,1 s |
| Interstellar, 4K HDR10 | 1,19 · 1,17 · 2,95 s | 11,3 · 11,1 · 8,6 s |
| Forrest, 4K HDR10 | 1,00 · 0,97 · 2,27 s | 9,2 · 9,1 · 7,0 s |

Du démarrage aux 30 premières secondes, Parfaits prend 0,87 s avec Fraunhofer, contre 1,08 s pour Jellyfin. Le serveur l'a choisi tout seul (`"aac_fraunhofer":true`).

**Mais la qualité du son, notée par ViSQOL** (les 5 extraits de 15 s de l'étape E ; en 5.1 chaque canal sauf le LFE, en stéréo gauche et droite ; encodés sur le portable, décodés et notés avec le FFmpeg de Jellyfin et le ViSQOL d'OVH) :

| Extrait | `aac` `nmr` 5.1 640 · 384 · stéréo 192 | Fraunhofer, sa bande par défaut | **Fraunhofer, bande à 20 kHz** |
|---|---|---|---|
| Forrest, bus | 4,726 · 4,708 · 4,707 | 4,725 · 4,691 · 4,708 | 4,726 · 4,688 · **4,710** |
| Heart, eau | **4,702** · **4,602** · 4,636 | 4,651 · 4,529 · 4,535 | 4,690 · 4,596 · **4,640** |
| Heart, feu | **4,693** · **4,499** · **4,636** | 4,585 · 4,390 · 4,402 | 4,669 · 4,471 · 4,617 |
| Interstellar, couloir | 4,701 · **4,679** · 4,679 | 4,719 · 4,671 · 4,703 | **4,718** · 4,660 · **4,702** |
| Interstellar, dialogue | 4,715 · 4,706 · 4,714 | 4,727 · 4,721 · 4,723 | **4,725** · **4,721** · **4,722** |
| Moyenne | 4,707 · 4,639 · 4,674 | 4,681 · 4,600 · 4,614 | 4,706 · 4,627 · 4,678 |

- **Par défaut, Fraunhofer coupe les aigus trop bas** et perd jusqu'à 0,23 sur Heart (le feu, en stéréo). C'est le réglage de Jellyfin. Les notes de `libfdk_aac` de Jellyfin et celles de notre programme sont les mêmes au millième près, sur les deux extraits de Heart.
- **Avec la bande à 20 kHz** (`protoflix-fdk-aac`, `AACENC_BANDWIDTH`) : jeu égal en moyenne à 640 kb/s et en stéréo, meilleur sur Interstellar, mais toujours 0,02 de moins sur le feu de Heart. À 384 kb/s en 5.1, il reste derrière sur 4 extraits sur 5.

**Décision (l'utilisateur, 2026-11-29) : pas de Fraunhofer, notre `aac` accéléré à la place.** Programme, encodeur et libfdk-aac sont retirés de la construction (ADR 0055, abandonnée).

**Notre `aac` `nmr`, profilé** (FFmpeg 9.1 réduit à l'AAC, avec ses symboles, sur le portable ; `perf`, 60 s de Parfaits en 5.1 à 640 kb/s, un cœur, 2,41 s) :
- coût d'une bande à un facteur d'échelle (`quantize_and_encode_band_cost_*`) : 48 %, dont 28,5 % pour le livre des grandes valeurs (ESC) ;
- une étape du treillis des facteurs d'échelle (`nmr_trellis_step_c`) : 23 % ;
- le reste : moins de 4 % par fonction.

**Le treillis en vecteurs** (`codecs/aacenc_trellis_protoflix.c`, patch `0021`) : l'indice du coût d'arête ne dépend que de l'écart entre deux candidats, si bien que les candidats passent 8 par 8 (AVX2) ou 4 par 4 (SSE2), en gardant l'ordre des comparaisons. Même résultat au bit près sur 3 millions de cas aléatoires, égalités comprises. Seule, l'étape va 1,4 fois plus vite en SSE2 et 3,6 fois en AVX2 (la version à 8 voies compilée pour SSE2 était 10 fois plus lente : GCC coupe mal les vecteurs de 256 bits). Dans l'encodeur, 60 s :

| | FFmpeg 9.1 | Treillis en vecteurs |
|---|---|---|
| 5.1, 640 kb/s | 2,41 s | **2,17 s** |
| Stéréo, 192 kb/s | 0,85 s | **0,78 s** |

Les fichiers sont identiques à l'octet près (même MD5, `-fflags +bitexact`), à 640 et 384 kb/s en 5.1 et en stéréo. Sur ARM, rien ne change encore : pas mesuré.

**Les courbes de coût des bandes sur plusieurs fils** (patch `0022`, l'accord de l'utilisateur : « Oui, vas-y »). Dans `nmr_setup_channel`, la passe 1 calcule, pour chaque bande, le coût de chaque facteur d'échelle candidat (`nmr_band_curve`), et la passe 2 l'affine autour du choix. Ce calcul est la plus grosse part de l'encodeur.
- **Chaque bande ne lit que ses coefficients et n'écrit que ses propres cases** du cache (indexé par la bande) et ses lignes. Le seul tampon partagé, `s->qcoefs`, devient local au calcul de coût.
- **L'ordre et la numérotation des bandes restent ceux d'origine.** La passe 1 décide d'abord, dans l'ordre, quelles bandes ont une courbe : c'est le cas exactement quand leur premier candidat trouve un livre de codes, `find_min_book(maxval, lo) > 0`, le premier test de `nmr_band_curve`. Les courbes se calculent ensuite en parallèle.
- **Jusqu'à 4 fils** (`avpriv_slicethread`), un par processeur par défaut. Le CLI de FFmpeg met les fils des encodeurs en automatique. L'encodeur déclare `FF_CODEC_CAP_AUTO_THREADS`, sans quoi libavcodec ramène `thread_count` à 1.

**Même sortie à l'octet près :** 136 fichiers sur 136 ont le même MD5 que FFmpeg 9.1 tel quel, avec 1, 2 et 4 fils et en automatique. Les cas essayés :
- les 5 extraits de l'étape E et 60 s de Parfaits ;
- en 5.1 à 640, 384 et 256 kb/s, et en stéréo à 192 et 128 kb/s ;
- stéréo à 44,1 kHz, mono à 64 kb/s, et VBR (`-q:a 2`).

60 s, portable (Ryzen 5 5600H) :

| | FFmpeg 9.1 | Treillis en vecteurs | + 2 fils | + 4 fils | + automatique (4) |
|---|---|---|---|---|---|
| 5.1, 640 kb/s | 2,41 s | 2,23 s | 1,80 s | 1,59 s | **1,54 s** |
| Stéréo, 192 kb/s | 0,85 s | 0,79 s | 0,66 s | 0,59 s | **0,58 s** |

36 % de moins en 5.1, 31 % en stéréo. 30 s de 5.1 prennent maintenant environ 0,77 s, autant que `libfdk_aac` de Jellyfin sur le N100 (1,06 s sur un cœur, une machine plus lente). Ce qui reste sur le fil principal, c'est surtout le treillis lui-même (une programmation dynamique, d'une bande à la suivante) et l'analyse psychoacoustique.

**Le coût d'une bande, quand seul le coût est demandé** (patch `0023`, à la question de l'utilisateur : « ça vaudrait quand même le coup d'optimiser le coût de la bande ? »). Les courbes demandent le coût sans flux de bits ni coefficients en sortie (`pb` et `out` nuls). Pour les livres non signés, un chemin à part fait les mêmes opérations flottantes, sur les mêmes opérandes, dans le même ordre, et rien d'autre :
- **il lit les valeurs quantifiées elles-mêmes :** dans le livre 11, la valeur 16 est l'échappement (le 64,0 de la table), et une valeur est non nulle exactement quand son code l'est ;
- **le calcul de l'échappement est fait d'avance pour toute la bande,** en vecteurs : le flottant de `quant()` (`sqrt`, multiplication, `sqrt`, plus l'arrondi). `sqrtps` arrondit comme `sqrtss`, et la conversion en entier ne se fait que pour un vrai échappement.

Les tests du chemin d'encodage, coefficient par coefficient, empêchaient le compilateur de bien optimiser la boucle. Le même chemin pour les livres signés n'a rien donné de mesurable (0,62 contre 0,64 s en stéréo) : non retenu.

**Même sortie à l'octet près :** 136 fichiers sur 136, les mêmes cas que plus haut. 60 s, portable :

| | FFmpeg 9.1 | + treillis + fils (`0021`, `0022`) | **+ coût seul (`0023`)** |
|---|---|---|---|
| 5.1, 640 kb/s, 1 fil | 2,41 s | 2,23 s | **1,79 s** |
| 5.1, 640 kb/s, automatique | 2,41 s | 1,54 s | **1,35 s** |
| Stéréo, 192 kb/s, 1 fil | 0,85 s | 0,79 s | **0,64 s** |
| Stéréo, 192 kb/s, automatique | 0,85 s | 0,58 s | **0,50 s** |

Sur un seul fil, l'encodeur fait 26 % de travail en moins ; avec les fils, il va 44 % plus vite en 5.1 et 41 % en stéréo.

**Construit et essayé dans le serveur** (`deploy/package/ffmpeg.sh`, Debian 12, patchs `0021` à `0023`). Le FFmpeg construit donne les mêmes octets que celui de la 0.1.0 (60 s de Parfaits en 5.1 à 640 kb/s et en stéréo à 192 kb/s, même MD5) et encode les 60 s de 5.1 en 1,49 s au lieu de 2,50. Le banc du portable, processeur seul, serveur de `main`, deux passages :

| Extrait | Premier segment, 0.1.0 · maintenant · Jellyfin | 30 premières s, 0.1.0 · maintenant · Jellyfin |
|---|---|---|
| Parfaits (son seul) | 0,22 · **0,16** · 0,58 s | 1,16 · 0,70 · **0,50** s |
| Heart, 4K SDR | 1,00 · 1,01 · 2,08 s | 10,2 · 9,8 · 6,1 s |
| Interstellar, 4K HDR10 | 1,16 · 1,2 · 2,95 s | 12,1 · 11,3 · 8,6 s |
| Forrest, 4K HDR10 | 1,02 · 1,00 · 2,27 s | 10,0 · 9,3 · 7,0 s |

Le son seul va aussi vite qu'avec Fraunhofer (0,70 s), sans rien changer au son. Du démarrage aux 30 premières secondes, Parfaits prend 0,86 s, contre 1,08 s pour Jellyfin.

**Où reste le temps, et un treillis élagué : écarté** (2026-11-29, portable, 60 s de Parfaits en 5.1 à 640 kb/s). Selon le nombre de fils : 1,78 s avec 1, 1,55 s avec 2, 1,39 s avec 4, 1,35 s avec 6. Les fils ne gagnent que 24 % : le fil principal porte 42 % des échantillons de `perf`, les 7 fils des courbes 7 à 10 % chacun. Sur le fil principal : le treillis (`nmr_trellis_step_avx2`) 24 %, les courbes qu'il prend lui aussi 27 %, `nmr_solve` 8 %, le modèle psychoacoustique 8 %. Le reste de la trame est séquentiel par nature : le réservoir de bits (`fill_level`) et le lambda commun passent d'un élément au suivant, et le treillis refait 20 à 30 bissections de lambda par canal et par trame, de quelques microsecondes chacune, trop courtes pour un autre fil.

Essai : parcourir les écarts de facteur d'échelle du plus petit au plus grand, et s'arrêter dès que `min(dpp) + lambda × bits` (avec l'enveloppe inférieure des bits, la table n'étant pas monotone) dépasse le meilleur de chaque voie. Même sortie à l'octet près (136 fichiers sur 136), mais plus lent :

| Meilleur de 5 | Avant | Treillis élagué |
|---|---|---|
| 5.1, 640 kb/s, automatique | **1,36 s** | 1,70 s |
| 5.1, 640 kb/s, 1 fil | **1,77 s** | 2,12 s |
| 5.1, 384 kb/s | **1,37 s** | 1,62 s |
| Stéréo, 192 kb/s | **0,51 s** | 0,62 s |
| Stéréo, 128 kb/s | **0,46 s** | 0,53 s |

La borne coupe peu (le plus petit `dpp` est souvent loin du candidat), et la boucle, branchue, perd ce que le parcours complet en vecteurs gagnait. Retiré.

**Deux blocs de candidats par passage sur k** (deux chaînes de comparaisons indépendantes au lieu d'une ; les k en plus ne lisent que des cases à +∞) : même sortie (136 sur 136), aucun gain (5.1 à 640 kb/s : 1,360 s contre 1,363 ; stéréo à 192 : 0,509 contre 0,505). Le processeur recouvrait déjà les blocs successifs. Retiré.

**La part séquentielle borne l'encodeur.** Avec 1, 2, 4 et 6 fils (1,78, 1,55, 1,39, 1,35 s), la part parallèle, environ 0,55 s sur un fil, se partage presque idéalement : la répartition entre fils coûte peu. Il reste environ 1,23 s sur le fil principal (treillis, bissections de lambda, modèle psychoacoustique), chaque canal partant de l'état laissé par le précédent.

**Le réglage `aac_nmr_speed`** (fenêtre de la passe fine plus étroite ; 60 s de 5.1 à 640 kb/s, meilleur de trois) : 0 (le nôtre) 1,346 s, 1 1,261 s, 2 1,236 s, 3 1,218 s, 4 1,190 s. Au plus 12 %, en cherchant moins bien : non retenu.

Sur le N100, 30 s de son 5.1 de Heart : notre `aac` 1,73 s (2,76 s de processeur), `libfdk_aac` 0,99 s (1,14 s).

**Six patchs de plus, même son à l'octet** (`0025` à `0030`, 2026-11-29, travail d'un agent, revu et mesuré de nouveau ici) :
- `0025` : toute la passe avant de `nmr_solve` en un seul appel vectoriel (`nmr_trellis_fwd`, AVX2 et SSE2), au lieu d'un appel par bande. Les tampons s'échangent au lieu d'être recopiés, les nœuds sont calculés en vecteurs, et la chaîne de dépendance passe par `min`. Le fichier `codecs/aacenc_trellis_protoflix.c` change avec lui.
- `0026` : chaque canal d'une paire garde son spectre pow34. La passe fine reprend les candidats déjà calculés par la passe grossière, et les courbes fines des deux canaux partent en un seul lot. Le cache de quantification ne sert plus aux courbes, et `qenergy` n'est plus calculé quand personne ne le lit.
- `0027` : la TNS recalculait la fenêtre de Hann, en cosinus, à chaque appel de `ff_lpc_calc_ref_coefs_f` : les poids sont gardés (`lpc.c`).
- `0028` : une réserve de fils propre à l'encodeur remplace `avpriv_slicethread`. La fin d'un lot se compte en tâches, et un fil sans travail attend 15 µs en tournant avant de s'endormir (le choix de l'utilisateur, contre aucune attente).
- `0029` : à un même lambda, les deux treillis d'une paire tournent sur deux fils.
- `0030` : décision de fenêtre, MDCT et première partie du modèle psychoacoustique, canal par canal sur les fils (plus de 2 canaux).

Contrôle : 136 fichiers sur 136 identiques à FFmpeg 9.1 d'origine (`exact.sh`, tous les nombres de fils). Portable, 60 s, meilleur de 5 :

| | Avant (`0021` à `0023`) | Après | Sans l'attente de 15 µs |
|---|---|---|---|
| 5.1, 640 kb/s | 1,349 s (2,41 s de processeur) | **0,796 s** (2,56 s) | 0,904 s (2,11 s) |
| 5.1, 640 kb/s, 1 fil | 1,786 s | **1,404 s** | 1,405 s |
| 5.1, 384 kb/s | 1,335 s | **0,807 s** | 0,889 s |
| Stéréo, 192 kb/s | 0,501 s | **0,318 s** | 0,353 s |
| Stéréo, 128 kb/s | 0,442 s | **0,286 s** | 0,307 s |

Écartés par l'agent : l'attente active dans `slicethread` de libavutil (elle toucherait tous les codecs) ; la TNS en parallèle (`s->lpc` est commun) ; la seconde partie du psy en parallèle (`min_snr` commun et gardé d'une trame à l'autre) ; recouvrir un élément avec le suivant (les décisions stéréo lisent ce que le solve précédent a calculé).

**Sur le N100**, construit par `deploy/package/ffmpeg.sh` : même son (MD5 identiques sur 30 s de Heart et de Parfaits). 30 s de 5.1 à 640 kb/s : Heart de 1,72 à **1,07-1,11 s**, Parfaits de 1,58-1,59 à **1,03-1,04 s**, contre 1,05-1,08 s pour `libfdk_aac`. Notre AAC va aussi vite que fdk. Dans le serveur, deux passages du banc, aucune conversion en erreur :

| Extrait | premier · t30 · total (s), avant | maintenant | Jellyfin QSV, total |
|---|---|---|---|
| Parfaits (son seul) | 0,27 · 1,49 · 1,76 | **0,22-0,23 · 0,93-0,94 · 1,15-1,17** | 1,45-1,87 |
| Heart 4K SDR | 0,32 · 3,49 · 3,81 | 0,32 · 3,45-3,49 · 3,77-3,81 | 4,25 |
| Interstellar 4K HDR10 | 0,50 · 5,03 · 5,53 | 0,49-0,52 · 5,00-5,01 · 5,49-5,53 | 6,37 |
| Forrest 4K HDR10 | 0,47 · 3,60 · 4,07 | 0,45-0,46 · 3,60-3,67 · 4,06-4,12 | 4,80 |

Le son seul passe devant Jellyfin. Le prix, sur le N100 : l'attente des fils. Le processeur pendant t30 monte là où le son 5.1 est converti, Heart de 5,9 à 7,8 s et Interstellar de 8,5 à 11,0 s ; Forrest (son copié) ne bouge pas. Soit environ 2 s de processeur de plus par 30 s de son 5.1, ou 7 % d'un cœur en lecture au temps réel.

**La réduction 4K → 1080p : zscale ou swscale ?** (portable, notre FFmpeg 9.1). Chaque réduction seule, face à zscale en spline36 (l'idéal de l'étape A), sur 10 s, et son temps pour 30 s, décodage compris (meilleur de trois) :

| Réduction | Heart (SDR), 2 scènes : PSNR Y · SSIM · 30 s | Forrest (HDR10, 10 bits) : PSNR Y · SSIM · 30 s |
|---|---|---|
| zscale bicubique (le serveur) | 59,6 / 59,7 dB · 0,99947 / 0,99953 · 5,34 / 5,54 s | 66,7 dB · 0,99992 · 5,63 s |
| swscale bicubique | 58,3 / 58,2 · 0,99909 / 0,99912 · 5,23 / 5,28 | 66,9 · 0,99988 · 5,50 |
| swscale bicubique, `accurate_rnd+full_chroma_int` | **61,2 / 61,1 · 0,99962 / 0,99966** · 5,26 / 5,29 | 66,9 · 0,99988 · 5,53 |
| swscale spline | 57,3 / 57,2 · 0,99873 / 0,99872 · 5,93 / 5,89 | 68,3 · 0,99989 · 6,24 |
| swscale lanczos | 58,6 / 58,6 · 0,99908 / 0,99912 · 5,70 / 5,70 | 68,1 · 0,99989 · 5,76 |

- **Dans FFmpeg 9.1, swscale répartit son travail sur plusieurs fils** : il ne va plus 4 fois moins vite que zscale, comme le dit le commentaire de `softScale` (mesuré avec un FFmpeg plus ancien).
- **En mode précis, swscale est plus proche de l'idéal en SDR, et un peu plus rapide.** Mais de bout en bout, avec x264 tel que le serveur le lance (30 s de Heart, trois passes) : 12,66 s contre 12,77 s, moins de 1 %. Non retenu : trop peu, et un FFmpeg du système plus ancien en serait ralenti.

**Ce que coûtent vraiment la réduction et les tons, et le filtre « réduction 2:1 + tons » d'un seul tenant** (portable, 30 s de Forrest 4K HDR10 vers 802 lignes). Les filtres seuls, sur 8 images décodées rejouées par `loop` (le décodage ne compte presque plus), sur 720 images :

| Filtres | Un fil de filtre : durée, processeur | Fils automatiques : durée, processeur |
|---|---|---|
| `loop` seul (la base) | 1,19 s, 5,4 s | 1,12 s, 5,0 s |
| + zscale | 2,71 s, 6,7 s | 2,02 s, 13,9 s |
| + zscale + nos tons | 6,67 s, 10,4 s | 2,76 s, 19,6 s |
| + swscale précis | 3,66 s, 7,8 s | 1,91 s, 11,7 s |
| + swscale précis + nos tons | 7,67 s, 11,5 s | 2,71 s, 18,7 s |

Sur un fil, zscale coûte 1,5 s pour 30 s de 4K, et nos tons 4,0 s. Dans la chaîne complète du serveur, cela fait environ 5,5 s sur les quelque 100 s de processeur d'une conversion. Un filtre d'un seul tenant n'en ferait gagner qu'une partie : **1 à 2 % du processeur au plus. Non entrepris** (plusieurs jours de travail pour ce gain).

**Les fils du décodeur et des filtres.** Le décodage et les filtres seuls, 30 s, sans x264 :
- tout automatique (le serveur) : 6,6 s, 61 s de processeur ;
- décodeur 6 fils, filtres 2 : 6,7 s, 39 s ;
- décodeur 4 fils, filtres 2 : 7,2 s, 33 s.

Dans la chaîne complète (x264 sur 12 fils, `subme=4`, 8 Mb/s), une passe chacune :

| Décodeur, filtres | Seule : durée, processeur | 2 à la fois, chacune | 3 à la fois, chacune |
|---|---|---|---|
| automatique (le serveur) | 10,58 s, 111 s | 1,45 × le temps réel | 0,94 × |
| 6 fils, 2 fils | 10,27 s, 106 s | 1,46 × | 0,97 × |
| 4 fils, 2 fils | 10,49 s, 100 s | 1,48 × | 0,97 × |
| 6 fils, 4 fils | 10,40 s, 107 s | 1,46 × | 0,96 × |

Les fils en trop brûlent du processeur dans le décodeur et les filtres, mais x264 aurait occupé ces cœurs de toute façon. De bout en bout, le gain est de 1 à 3 %, au niveau du bruit d'une seule passe. À confirmer par des passes répétées, et sur une autre machine, avant de changer le serveur.

**Confirmé par des passes répétées** (5 tours, les trois réglages en alternance stricte dans chaque tour) :

| Décodeur, filtres | Seule : durée (médiane, plage), processeur | 3 à la fois (médiane, plage) |
|---|---|---|
| automatique | 10,73 s (10,42-10,84), 115 s | 32,23 s (32,02-32,40) |
| 6 fils, 2 fils | **10,25 s** (10,13-10,34), 108 s | 31,05 s (30,71-31,19) |
| 4 fils, 2 fils | 10,41 s (10,29-10,59), 103 s | **30,92 s** (30,64-30,97) |

Les plages ne se chevauchent pas. **Retenu dans le serveur :** quand la vidéo est décodée par le processeur, le décodeur prend la moitié des processeurs logiques (de 2 à 6), et les filtres 2 fils (`-threads`, `-filter_threads`). Reste à vérifier sur le N100 (4 cœurs : 2 fils de décodeur).

**L'analyse du fichier par FFmpeg, bornée ?** Le serveur la laisse par défaut : jusqu'à 5 Mo ou 5 s de média lus avant le premier encodage. Premier segment, fichier froid, trois passes :
- avec `-analyzeduration 0 -probesize 64k`, sur le son seul, 265 → 230 ms, et 230 → 194 ms après un saut ;
- mais une image 4K ne tient pas dans 64 ko, et la chaîne vidéo doit lire la première. Avec `-probesize 1M`, le gain disparaît dans le bruit sur les quatre extraits, et la sortie de Heart change (framemd5).

**Non retenu.** Lancer FFmpeg lui-même ne coûte que 8 à 17 ms (`-version`).

**Le premier segment guetté toutes les 5 ms au lieu de 50.** À 50 ms, un démarrage ou un saut attendait 25 ms en moyenne pour rien.

**Les deux changements dans le serveur** (fils bornés et guet à 5 ms ; le banc du portable, processeur seul, deux passages, comparés à ceux de l'AAC accéléré) :

| Extrait | Premier segment | 30 premières s | Processeur | Pire saut |
|---|---|---|---|---|
| Forrest, 4K HDR10 | 0,995 → **0,875 s** | 9,34 → **9,09 s** | 99,5 → **94,0 s** | 1,70 → **1,51 s** |
| Interstellar, 4K HDR10 | 1,215 → **1,065 s** | 11,63 → **11,19 s** | 123,5 → **117,3 s** | 1,65 → **1,45 s** |
| Heart, 4K SDR | 1,010 → **0,925 s** | 9,84 → **9,55 s** | 106,0 → **102,6 s** | 1,12 → **1,04 s** |
| Parfaits, son seul | 0,160 → 0,155 s | 0,69 s | 1,4 s | 0,23 → **0,21 s** |

**Essayé, sans gain :**
- **L'encodeur AAC sur plus de 4 fils** (60 s de 5.1, deux passes) : 1,36 s avec 4, 6 ou 8 fils, et le processeur monte (2,1 → 2,7 s). C'est la partie séquentielle qui limite maintenant : le treillis, puis l'analyse psychoacoustique. On garde 4.
- **Les fils d'x264 et le premier segment** (Forrest 4K HDR10, fichier froid, trois passes) :

  | Fils d'x264 | Départ | Après un saut à 60 s |
  |---|---|---|
  | 12 | 1045-1117 ms | 1669-1771 ms |
  | 8 | 992-1006 | 1622-1719 |
  | 6 | 1063-1070 | 1689-1808 |
  | 4 | 1025-1076 | 1702-1738 |

  Au niveau du bruit : on garde les fils actuels.
- **Ce que coûte un saut :** environ 0,65 s de plus qu'un départ, en 4K sur le processeur.
- **Repartir de l'image clé précédente au lieu de la cible** (essayé à la demande de l'utilisateur, « Oui, essaie » ; non retenu). Le serveur le fait déjà pour la vidéo copiée (`firstFrame`, `alignAudio`). Pour une conversion, il fallait borner l'avance à 3 s : au-delà, on reverrait trop de film. Les images clés tombent à :
  - Heart : 0,5 à 1,1 s avant les cibles ;
  - Interstellar : 3,4 à 3,7 s ;
  - Forrest : 2,8 à 8,3 s.

  Un saut de Forrest à 64,44 s (image clé à 61,64 s), premier segment, fichier froid, quatre passes : 1218-1290 ms pour le saut précis, **1176-1209 ms** depuis l'image clé, soit 70 ms seulement. Le son et l'image restent calés dans les deux cas (vidéo à 0,083 s, son à 0). Le patch `0015` saute déjà, pendant un saut précis, les images que rien ne référence : décoder jusqu'à la cible coûte peu. Les 0,65 s viennent d'ailleurs : la lecture à froid à cet endroit du fichier, la recherche dans le Matroska. La sonde `firstFrame` coûte 11 à 23 ms fichier chaud (145 ms froid, mais FFmpeg relit ensuite ces données depuis le cache). Dans le serveur, deux passages : Heart 0,98 → 0,87 s en moyenne, Interstellar inchangé, Forrest plus lent à 50 % (1,06 → 1,53 s, non expliqué). Pour 70 ms, revoir jusqu'à 3 s de film ne vaut pas la peine.
- **Où passe le temps d'un saut, dans le serveur** (chronométrage provisoire de `Manager.Start`, non gardé ; banc du portable, processeur seul) :
  - arrêter l'ancienne conversion et effacer son dossier : 24 à 47 ms en 4K, 2 ms pour le son seul ;
  - lancer FFmpeg : moins de 1 ms (67 ms quand la vidéo est copiée : la sonde `firstFrame`) ;
  - le reste, 0,86 à 1,47 s, se passe dans FFmpeg.

  Presque tout l'arrêt, c'est la fin du processus tué (sa mémoire libérée), pas l'effacement. Les 0,65 s d'écart avec un départ tiennent surtout au contenu : un départ commence sur des images simples, un saut tombe en pleine scène.
- **Retenu : l'ancienne conversion finie en arrière-plan.** Lors d'un saut, son dossier est effacé derrière, et, quand aucune carte n'y travaillait (copie, ou tout sur le processeur), la fin du processus aussi. Sur une carte, on l'attend toujours : ses sessions d'encodage sont comptées. Sauts moyens, trois passages contre deux : Forrest 1,295 → **1,273 s**, Heart 0,982 → **0,958 s**, Interstellar 1,427 → **1,348 s**, son seul 0,210 → 0,209 s.
- **La sonde `firstFrame` avec l'analyse bornée** (`-analyzeduration 0 -probesize 32k`, fichier froid, 3 sauts par extrait). En 4K, rien ne change : environ 145 ms dans les deux cas. Sur Parfaits (H.264), elle passe de 192-231 ms à 152-170 ms, mais l'instant de décodage du premier paquet change (36 240 → 36 280 ms) : sans l'analyse, FFmpeg ne reconstruit pas les instants de décodage du H.264 de la même façon. Le calage du son sur l'image en dépend. **Non retenu.**

### Le portable sur ses cartes, face à Jellyfin (2026-11-29)

Le serveur de `main` (fils bornés, guet à 5 ms, AAC accéléré, son FFmpeg) et Jellyfin 12.4, sur la RTX 3050 (NVENC) puis sur l'iGPU Vega (VA-API). Emby n'a pas les cartes sans abonnement. `banc_portable.py`, deux passages, moyenne :

| Carte, extrait | Premier segment PF · JF | 30 premières s PF · JF | Saut moyen PF · JF |
|---|---|---|---|
| RTX, Parfaits (son seul) | **0,15** · 0,60 s | 0,70 · **0,56** s | **0,21** · 0,48 s |
| RTX, Heart 4K SDR | **1,92** · 2,17 s | 1,40 · **1,16** s | **0,52** · 0,80 s |
| RTX, Interstellar 4K HDR10 | **0,46** · 0,76 s | 1,98 · **1,46** s | **0,64** · 0,96 s |
| RTX, Forrest 4K HDR10 | **0,49** · 0,66 s | 1,52 · **1,07** s | **0,63** · 0,85 s |
| Vega, Parfaits | **0,15** · 0,59 s | 0,69 · **0,56** s | **0,22** · 0,46 s |
| Vega, Heart | **0,38** s · erreur 500 | 4,85 s · — | **0,48** s · — |
| Vega, Interstellar | **0,55** s · erreur 500 | 7,04 s · — | **0,88** s · — |
| Vega, Forrest | **0,44** s · erreur 500 | 5,32 s · — | **0,72** s · — |

- **Sur l'iGPU AMD, Jellyfin échoue sur les trois films 4K** (erreur 500 à chaque requête, aux deux passages) ; ProtoFlix les sert.
- **Le premier segment de Heart sur la RTX (1,9 et 2,2 s) est le réveil de la carte** (plus haut, 2026-11-24) : elle passe en premier après le son seul.
- **Sur la RTX, Jellyfin sert les 30 premières secondes plus vite.** Sa commande (son journal) : NVDEC, `scale_cuda`, `tonemap_cuda`, NVENC en **p1**, le son de Forrest copié comme chez nous.

**Où passe le temps sur la RTX** (30 s de Forrest, les étapes ajoutées une à une, la carte réveillée) :

| Étape | Temps cumulé |
|---|---|
| Décodage NVDEC | 1,49 s |
| + `scale_cuda` | 1,65 s |
| + nos tons CUDA | 1,67 s |
| + NVENC p4, 12 Mb/s | 2,02 s |

Le décodage va aussi vite chez Jellyfin (1,47 à 1,51 s, avec ou sans `-extra_hw_frames`, `-hwaccel_flags +unsafe_output` ou `-threads 1`). C'est NVENC en p4 qui ajoute 0,35 s. Par préréglage, trois passes : p1 1,74-1,75 s, p2 1,72-1,75 s, p3 1,76-1,79 s, p4 2,00-2,03 s.

**La qualité de p3 et p2 face à p4** (`bench/encoder-settings.sh` sur la RTX, 8 scènes de 10 s préparées comme le serveur et gardées sans perte, H.264, VBR, `tune hq` ; VMAF du FFmpeg de banc d'OVH, copié sur le portable). VMAF moyen / moyenne des 5 % pires :

| Scène | 12 Mb/s : p4 · p3 · p2 | 4 Mb/s : p4 · p3 · p2 |
|---|---|---|
| heart-a | 97,40/96,10 · 97,45/96,08 · 97,37/95,39 | 95,19/92,59 · 94,84/90,12 · 94,34/86,05 |
| heart-b | 97,21/96,16 · 97,30/96,13 · 97,27/95,69 | 94,71/88,27 · 94,53/88,90 · 94,25/88,16 |
| heart-c | 97,81/92,65 · 98,13/93,61 · 98,47/95,47 | 86,71/66,95 · 88,06/71,74 · 88,36/74,06 |
| forrest-a | 97,82/97,03 · 97,87/97,21 · 97,83/97,03 | 96,58/95,31 · 96,51/94,55 · 96,07/91,90 |
| forrest-b | 99,74/97,03 · 99,75/96,68 · 99,72/96,59 | 98,41/93,87 · 98,15/92,73 · 97,79/91,70 |
| inter-a | 98,91/97,08 · 98,93/97,14 · 98,86/96,89 | 97,81/95,36 · 97,64/94,57 · 97,03/92,37 |
| inter-b | 97,90/96,88 · 97,91/96,91 · 97,87/96,76 | 97,15/95,74 · 97,07/95,44 · 96,66/93,66 |
| parfaits | 97,92/96,03 · 97,99/96,24 · 97,92/96,16 | 95,98/92,73 · 96,19/93,30 · 96,04/92,56 |

- **À 12 Mb/s, p3 vaut p4** : moyenne au même niveau ou mieux, et 5 % pires à 0,35 près, voire mieux (heart-c +1). p2 perd 0,5 à 0,7 sur les pires images de deux scènes.
- **À 4 Mb/s, p3 perd** 0,8 à 2,5 sur les pires images de quatre scènes ; il ne gagne que sur heart-c, la plus dure.

**Retenu (2026-11-29) : p3 en H.264 à partir de 12 Mb/s, p4 en dessous, et p4 en HEVC (non mesuré).** La chaîne de la RTX en est 12 % plus rapide au débit du 1080p (1,77 contre 2,01 s pour 30 s de Forrest).

**Ce qui sépare encore la RTX de Jellyfin** (30 s de Forrest 4K HDR10, chaîne du serveur avec un seul fil de décodeur, une chose changée à la fois, meilleur de trois) :

| Commande | Durée |
|---|---|
| ProtoFlix (le serveur) | 1,73 s |
| … réduction bilinéaire au lieu de « lanczos » | 1,62 s |
| … réduction bicubique | 1,65 s |
| … tons sans le pic dynamique | 1,69 s |
| … NVENC p1 | 1,70 s |
| … `-hwaccel_flags +unsafe_output` | 1,71 s |
| Décodage NVDEC seul | 1,47 s |
| Jellyfin, sa commande (son FFmpeg) | **1,60 s** |

Les 8 % d'écart sont nos choix d'image : la réduction « lanczos » (0,11 s, et 2,4 à 5 points de VMAF de plus, plus haut), le pic de chaque scène (0,04 s), p3 (0,03 s). Dans `scale_cuda`, ce « lanczos » est un filtre à 4 points évalué à la position fractionnaire : en 2:1, elle vaut toujours 0,5, et le coût est celui des 16 lectures de texture par pixel. Une réécriture (deux passes séparables, ou fondue dans nos tons CUDA) ne rapporterait que 3 à 6 % à une conversion seule, déjà à 17 fois le temps réel, et aucune conversion de plus : à plusieurs, c'est NVDEC qui sature (une conversion occupe 53 à 58 % du calcul). Non entreprise.

### La mémoire de la RTX par conversion, et le mode hybride (2026-11-29)

La RTX 3050 du portable a 4 Go. Une conversion 4K HDR10 vers 1080p (Forrest, 12 Mb/s), pic de `memory.used` au-dessus de la carte au repos, échantillonné toutes les 100 ms :

| Montage | Mémoire de la carte | Processeur pour 30 s |
|---|---|---|
| A : tout sur la carte (le serveur) | **803 Mo** | 6,9 s |
| B : la carte décode et encode, le processeur réduit et fait les tons | 569 Mo | 15,8 s |
| C : la carte décode et réduit, le processeur fait les tons | 795 Mo | 12,5 s |
| D : le processeur décode, réduit et fait les tons, la carte encode | **157 Mo** | (décodage 4K compris) |
| A, 2 à la fois | 1 578 Mo | |
| A, 4 à la fois | 3 166 Mo | |

Étape par étape, montage A (10 s) :

| Étape | Mémoire de la carte |
|---|---|
| Contexte CUDA seul | 78 Mo |
| NVENC seul, 1080p depuis la mémoire | 157 Mo |
| Décodage NVDEC 4K HEVC 10 bits | **653 Mo** (635 Mo avec les images téléchargées) |
| + `scale_cuda` | 673 Mo |
| + tons CUDA | 711 Mo |
| + NVENC | 799 Mo |

Ce sont les surfaces de NVDEC qui pèsent (environ 23 images 4K en 10 bits, 25 Mo chacune) : ni `-extra_hw_frames 0` ni le téléchargement des images n'y changent rien. Le mode hybride utile est donc D : décodé par le processeur, encodé par la carte.

(Lancé dans une unité systemd sans `HOME`, FFmpeg recompile notre filtre de tons CUDA à chaque fois, environ 6 s. Le serveur garde son propre cache, `cudacache.go`.)

**Retenu : le mode hybride, en option** (`PROTOFLIX_TRANSCODE_HYBRID=true`, éteint par défaut ; à la demande de l'utilisateur). Quand la carte tient déjà son maximum de conversions, la suivante est décodée, réduite et tonemappée par le processeur, puis encodée par la carte, au lieu d'être refusée. Ce mode accepte au plus un quart des processeurs logiques en conversions de ce genre, et un saut dans l'une d'elles la garde ainsi. Six lectures 4K HDR10 à la fois sur la RTX, 3 comptes (2 conversions au plus par compte), chacune servant 30 s au plus vite :

| | Lectures servies | Pic de mémoire de la carte | Durée pour 30 s, chacune |
|---|---|---|---|
| Option éteinte | 4 (les 2 autres : 503, serveur occupé) | 3 638 Mo | 5,7 à 7,8 s |
| Option allumée | **6** | 3 683 Mo | 4,3 à 17,6 s sur la carte, **24,4 et 28,9 s** en hybride |

Les deux hybrides tiennent tout juste le temps réel sur ce Ryzen 5 5600H (6 cœurs), et ralentissent les conversions de la carte, qui restent bien au-dessus. Sur un processeur plus faible, ils ne le tiendraient pas : l'option reste éteinte par défaut.

### Tout ce que coûte une lecture, sur le portable (2026-11-29)

`bench/banc_portable.py` avec son relevé des ressources (de la requête aux 30 premières secondes servies, toutes les 100 ms), serveur de `main` (NVENC p3, fils bornés, AAC accéléré), Jellyfin 12.4, Emby 4.10.2 ; deux passages, moyenne. Processeur : secondes du service, FFmpeg compris. Mémoire : pic au-dessus de l'avant-requête, **cache des fichiers compris** (`memory.current` du cgroup). Flux : octets reçus par seconde de film.

| Chaîne, extrait | Serveur | 1er segment | 30 premières s | Saut moyen | Processeur | Mémoire + | Flux | Carte |
|---|---|---|---|---|---|---|---|---|
| Processeur, Parfaits | PF | **0,15 s** | 0,69 s | **0,21 s** | 1,6 s | 37 Mo | 6,9 Mb/s | |
| | JF | 0,59 | **0,57** | 0,46 | 1,6 | 81 | 8,6 | |
| | Emby | 0,51 | 0,83 | 0,75 | 1,6 | 36 | 7,5 | |
| Processeur, Heart 4K SDR | PF | **0,94** | 9,78 | **0,98** | 111 s | 606 | 9,1 | |
| | JF | 2,12 | 6,73 | 4,58 | 92 | 728 | 3,2 | |
| | Emby | 1,33 | **6,26** | 4,28 | **75** | 696 | 2,9 | |
| Processeur, Interstellar 4K HDR10 | PF | **1,16** | 11,86 | **1,39** | 132 | 938 | 6,2 | |
| | JF | 2,97 | 9,79 | 6,18 | 132 | 1 191 | 3,3 | |
| | Emby | 1,67 | **8,01** | 5,53 | **94** | 1 124 | 2,3 | |
| Processeur, Forrest 4K HDR10 | PF | **0,89** | 9,43 | **1,35** | 104 | 758 | 4,1 | |
| | JF | 2,54 | 7,60 | 5,65 | 105 | 1 004 | 2,9 | |
| | Emby | 1,31 | **6,48** | 5,00 | **76** | 944 | 2,5 | |
| RTX, Heart | PF | **0,38** | 1,35 | **0,48** | 2,8 | 297 | 13,3 | calcul 39 %, enc. 52 %, déc. 66 %, 481 Mo |
| | JF | 0,67 | **1,17** | 0,78 | 2,4 | 152 | 13,7 | 16 %, 44 %, 65 %, 427 Mo |
| RTX, Interstellar | PF | **0,49** | 1,98 | **0,67** | 3,3 | 332 | 6,2 | 58 %, 76 %, 60 %, 986 Mo |
| | JF | 0,76 | **1,46** | 0,96 | 2,4 | 158 | 11,2 | 39 %, 50 %, 70 %, 826 Mo |
| RTX, Forrest | PF | **0,48** | 1,52 | **0,62** | 1,1 | 329 | 4,1 | 53 %, 70 %, 56 %, 841 Mo |
| | JF | 0,66 | **1,12** | 0,82 | 1,1 | 144 | 10,0 | 36 %, 46 %, 64 %, 687 Mo |
| iGPU AMD, Heart | PF | **0,38** | 4,82 | **0,48** | 4,2 | 252 | 13,0 | occupation 24 %, VRAM 44 Mo, GTT 370 Mo |
| iGPU AMD, Interstellar | PF | **0,59** | 7,02 | **0,97** | 5,5 | 294 | 6,3 | 42 %, 80 Mo, 966 Mo |
| iGPU AMD, Forrest | PF | **0,44** | 5,29 | **0,73** | 1,8 | 296 | 4,1 | 38 %, 85 Mo, 726 Mo |
| iGPU AMD, les trois 4K | JF | erreur 500 aux deux passages | | | | | | |

- **Démarrage et sauts : ProtoFlix devant partout**, souvent de 2 à 5 fois.
- **Sur le processeur, Emby va le plus vite et consomme le moins** : il ne mappe pas les tons HDR et envoie le flux le plus pauvre (2,3 à 2,9 Mb/s). ProtoFlix et Jellyfin consomment autant, mais sur les films 4K ProtoFlix envoie 1,4 à 2,8 fois le débit de Jellyfin (1,6 à 3,1 fois celui d'Emby) pour une meilleure image (étapes A et D). Sur Parfaits, où seul le son est converti, il envoie moins : 6,9 Mb/s contre 8,6 et 7,5.
- **Sur la RTX, Jellyfin finit les 30 s plus vite** : c'est surtout la réduction Lanczos de ProtoFlix (+0,16 s pour 30 s, pour 2,4 à 5 points de VMAF de plus, plus haut). Jellyfin envoie 10 à 11 Mb/s quand la source n'en fait que 3,5 à 5,4 (Forrest, Interstellar) ; ProtoFlix s'arrête au débit de la source.
- **La mémoire de ProtoFlix sur les cartes** (+297 à +332 Mo, contre +144 à +158 pour Jellyfin) compte le cache des fichiers que sa lecture anticipée (ADR 0029) remplit : à séparer de la vraie mémoire (relevé suivant).
- **Les disques n'y figurent pas :** sur la clé live, les films sont en mémoire (0 octet lu). À mesurer sur une machine à vrais disques.

**La mémoire des programmes, à part du cache des fichiers** (`memory.stat` du cgroup : `anon` et `file`, pic au-dessus de l'avant-requête ; un passage) :

| Chaîne, extrait | ProtoFlix : programmes · cache | Jellyfin : programmes · cache |
|---|---|---|
| RTX, Parfaits | 14 · 22 Mo | 52 · 27 Mo |
| RTX, Heart | **231** · 62 | 91 · 54 |
| RTX, Interstellar | **289** · 36 | 100 · 47 |
| RTX, Forrest | **294** · 29 | 101 · 41 |
| Processeur, Parfaits | 14 · 23 | 49 · 27 |
| Processeur, Heart | 573 · 29 | 716 · 13 |
| Processeur, Interstellar | 914 · 22 | 1 176 · 12 |
| Processeur, Forrest | 741 · 13 | 989 · 11 |

Sur le processeur, ProtoFlix prend moins de mémoire que Jellyfin. **Sur la RTX, sa chaîne en prend 2,5 à 3 fois plus** ; le cache des fichiers n'y est presque pour rien. Piste : Jellyfin passe `-threads 1` au décodeur quand la carte décode, ProtoFlix laisse FFmpeg ouvrir un contexte de décodage par fil (à mesurer).

**Mesuré, et retenu : un seul fil de décodeur quand la carte décode.** Les chaînes du serveur (telles que `Args` les écrit), 30 s de Forrest 4K HDR10, mémoire maximale de FFmpeg (`maxrss`) et durée, trois passes en alternance :

| Chaîne | Fils au choix de FFmpeg | `-threads 1` |
|---|---|---|
| RTX (NVDEC, `scale_cuda`, tons CUDA, NVENC) | 468 Mo, 1,75-1,87 s (une passe à 3,58 s) | **249 Mo**, 1,69-1,71 s |
| iGPU Vega (Vulkan de bout en bout) | 331-338 Mo, 5,79-5,80 s | **111-112 Mo**, 5,67-5,70 s |

Chaque fil gardait son propre contexte de décodage, pour rien. Le serveur passe maintenant `-threads 1` dès que le décodage passe par `-hwaccel`. Dans le serveur (banc du portable, un passage), la mémoire des programmes pendant une conversion 4K passe de 231-294 Mo à **74-92 Mo** sur la RTX (Jellyfin : 91-101 Mo), et à **54-67 Mo** sur l'iGPU. Le premier segment y gagne quelques centièmes (RTX : 0,34-0,45 s au lieu de 0,38-0,49).

**La mémoire de la carte aussi, et donc le nombre de conversions qu'elle tient** (RTX 3050 4 Go, chaîne du serveur, 30 s de 4K HDR10, pic de `memory.used`) :

| Décodeur | 1 conversion | 4 à la fois | 5 à la fois | 6 à la fois |
|---|---|---|---|---|
| Fils au choix (avant) | 799 Mo | 3 188 Mo | erreurs | erreurs |
| `-threads 1` | **539 Mo** (Forrest), 630 Mo (Interstellar) | 2 148 Mo | 2 684 Mo | 3 242 Mo (6 Forrest), 3 574 Mo (3 + 3) |

Hors du serveur, 6 conversions mélangées passent. Dans le serveur, la sixième manquait de mémoire juste après son premier segment, deux fois sur trois : la carte culminait à 3,75 Go, et le serveur prend aussi la sienne. Cette lecture restait bloquée, sans un mot dans le journal.

**Retenu :**
- **le nombre de conversions sur une carte Nvidia, d'après sa mémoire** (`nvidia-smi`) : 650 Mo chacune, 400 Mo de marge, de 2 à 6 (`nvidiaEncodesFor`) ; 4 si la mémoire est inconnue. La RTX 3050 de 4 Go en prend 5, au lieu des 4 fixes d'avant ;
- **une conversion qui s'arrête d'elle-même en erreur est écrite dans le journal**, avec sa commande et la fin de la sortie de FFmpeg.

Six lectures 4K HDR10 (Forrest et Interstellar en alternance), 3 comptes :

| | Lectures servies | Pic de la carte | Durée pour 30 s, chacune |
|---|---|---|---|
| Hybride allumé, 3 essais | **6 sur 6** à chaque fois (5 sur la carte, 1 en hybride) | 3 474-3 492 Mo | 7,0 à 11,1 s sur la carte, **11,8 à 12,0 s en hybride** |
| Hybride éteint | 5, la sixième refusée proprement (503) | 3 150 Mo | 6,1 à 9,5 s |

La conversion hybride tient maintenant 2,5 fois le temps réel (24 à 29 s pour 30 s avant le fil de décodeur unique et les fils bornés).

**Sur l'iGPU Vega, la mémoire du système que prend une conversion** (Interstellar 4K HDR10, 30 s, chaîne du serveur en Vulkan de bout en bout, un seul fil de décodeur ; trois passes). `MemAvailable` baisse de **546, 563 et 546 Mo** ; la GTT de l'amdgpu monte de 660, 664 et 636 Mo, la VRAM de 91 Mo, quand le processus seul n'en garde que 112 (`maxrss`). Sur l'iGPU, ce sont les surfaces de Vulkan, prises dans la RAM (GTT), qui pèsent : le fil de décodeur unique n'y change presque rien. Compter environ 560 Mo de RAM par conversion 4K HDR10 sur l'iGPU.

Étape par étape (10 s d'Interstellar, un seul fil de décodeur ; pic au-dessus du repos) : décodage Vulkan seul, GTT +585 Mo, VRAM +86 Mo, `maxrss` 116 Mo ; + `scale_vulkan`, +628 Mo ; + nos tons, +596 Mo ; + `h264_vulkan` (la chaîne du serveur), +658 Mo, VRAM +94 Mo, `maxrss` 121 Mo. Presque tout vient des surfaces du décodeur. Non poursuivi : la RAM n'est pas la priorité (l'utilisateur).

### Plusieurs cartes à la fois : la RTX et l'iGPU ensemble (2026-11-29)

Le mode de l'ADR 0061 : toutes les chaînes de la machine à la fois, chaque conversion placée sur celle qui lui convient. Il est réglé dans l'administration et éteint par défaut.

**Conditions :**
- **Machine :** le portable (Ryzen 5 5600H, iGPU Vega en VA-API sur renderD129, RTX 3050 4 Go), Ubuntu 26.04 en clé live, noyau 7.0, pilote Nvidia 595.84.
- **Logiciel :** le serveur de la branche du mode, le FFmpeg à l'AAC accéléré (`/opt/pf/ff-aac`).
- **Lectures :** Forrest (3840×1604, HDR10) et Interstellar (3840×2160, HDR10), extraits de 2 min, à tour de rôle, vers 1080p H.264 pour un navigateur, lancées à 0,5 s d'écart. Chacune lit ses 30 premières secondes au plus vite (`multi_cartes.py`).
- **Avant chaque passage**, la RTX est endormie.
- **Mémoire disponible :** 10,7 Go, après l'arrêt d'un essai Docker qui en tenait 7,4 (2,9 Go avant).

| Mode | Lectures servies | Durée pour 30 s, chacune | Premier segment | Pic de mémoire de la RTX |
|---|---|---|---|---|
| Une seule carte (comme avant) | **4** sur 12, toutes sur la RTX | 5,0 à 7,8 s | 0,43 à 0,84 s | 3 638 Mo |
| Toutes les cartes | **8** sur 12 : 4 sur l'iGPU, 4 sur la RTX | iGPU 21,2 à 24,3 s (1,23 à 1,42×) ; RTX 5,3 à 8,8 s (3,4 à 5,7×) | 0,45 à 1,82 s | 3 764 Mo |

Ce passage à 8 lectures a été refait trois fois, à l'identique, avec ou sans l'hybride et le processeur permis. Ceux-ci ne prennent rien ici : leur prévision dit qu'ils ne suivraient pas à côté des cartes occupées.

**Les réglages, tirés de ces passages :**
- **L'iGPU en premier.** À image égale, l'iGPU prend la lecture avant la RTX : il ne dort pas. La RTX n'est réveillée que pour la 5e lecture, ou pour ce qu'elle seule fait.
- **Une TV HDR va sur la RTX.** Une TV HDR limitée à 4 Mb/s, qui demandait une conversion, y est allée (`only_chain`).
- **La capacité de l'iGPU : 3,5 charges.** À cinq films (3,96 charges), l'iGPU tombait à 1,0 à 1,2 fois le temps réel ; les deux derniers ne suivaient plus.
- **La mémoire de la RTX :** prévue à 3 612 Mio pour ses quatre conversions, mesurée à 3 650.
  - La formule compte environ 33 images décodées à la taille codée. Forrest, 3840×1608 codées en 10 bits, fait les 803 Mio mesurés plus haut. Un vrai 4K est estimé à 1 003 Mio.
- **La mémoire du système :**
  - une conversion de l'iGPU prenait 530 Mio de `MemAvailable` (Interstellar) ;
  - le noyau a vu 300 Mio pour un FFmpeg de la RTX.
  - Recalée après la fusion avec `-threads 1`, qui fait perdre à FFmpeg environ 220 Mo de mémoire propre par conversion sur carte (relevé précédent). Comptés désormais : 250 Mio pour une conversion sur la RTX, 900 Mio sur le processeur.
  - Sur l'iGPU, le fil unique ne change presque rien. Remesuré avec le serveur fusionné, Interstellar sur 3 passes : `MemAvailable` −546 à −563 Mo, dont la GTT +636 à +664 Mo ; FFmpeg seul, 112 Mo. Le placement compte donc 560 Mio pour un 4K 10 bits sur l'iGPU (180 Mio et 16 images décodées).
  - Avec le décodeur à un fil et la RTX à 5 conversions (`nvidiaEncodesFor`), la mémoire **de la carte** est recalée sur les mesures à un fil : Forrest 539 Mio, Interstellar 630 Mio. Le placement compte 295 Mio, plus environ 14 images décodées, plus 15 % pour les pics. La carte garde 400 Mio. Ainsi 5 films 4K tiennent sur la RTX de 4 Go, et 6 Forrest non : c'est la sixième qui y manquait de mémoire. Le passage à 8 lectures ci-dessus a été mesuré avant ces deux changements.

**Trois défauts trouvés en mesurant, corrigés :**
- **La chaîne n'était pas transmise.** La séance démarrait sans la chaîne de son plan : tout partait sur la RTX par l'ancien chemin.
- **Le noyau a tué le serveur, deux fois.** Cinq conversions placées en 0,6 s ont épuisé les 2,9 Go disponibles : leur mémoire n'apparaît dans `MemAvailable` qu'une fois lancées. Le serveur compte désormais :
  - chaque conversion par son estimation, jusqu'à son premier segment ;
  - la mémoire du système pour toutes les cartes, pas seulement l'iGPU ;
  - et il garde 1 Gio.

  Avec 2,9 Go disponibles, il sert 2 lectures et refuse proprement les autres.
- **Un seul FFmpeg tué arrêtait tout le service.** systemd applique par défaut `OOMPolicy=stop` : le service entier tombait, et toutes les lectures avec. Les unités livrées ont désormais `OOMPolicy=continue`, et seul le moteur tué tombe : chaque moteur se met déjà en tête de liste du noyau (`oom_score_adj` à 1000).

**Le mode hybride et le processeur seul, à côté des cartes occupées :**
- **Hybride :** deux lectures décodées par le processeur tenaient 0,52 à 0,66 fois le temps réel (45 à 58 s pour 30 s). C'est pourquoi la dernière place d'une carte, sa réserve, passe maintenant avant elles.
- **Processeur seul :**
  - trois lectures à 0,28 à 0,30 fois le temps réel, et une seule à 0,71 à 0,83, alors que sa prévision disait 2,2 ;
  - il ralentissait les lectures de la RTX : 17 à 20 s pour 30 s, au lieu de 5 à 9 ;
  - la prévision compte maintenant ce que le processeur fait déjà : un quart par conversion sur une carte, une entière par conversion hybride ou sur le processeur, et une marge de 1,5.

**Remesuré après la fusion avec `main` (2026-12-01).**

**Conditions :**
- **Machine :** le même portable, toujours sur la clé live (adresse 192.168.1.78, la box l'a changée).
- **Logiciel :**
  - le serveur de la branche fusionnée : décodeur à un fil, RTX à 5 conversions (`nvidiaEncodesFor`), réglage « Jamais de pause » ;
  - le FFmpeg `/opt/pf/ffmpeg` (9.1-protoflix), puisque `/opt/pf/ff-aac` n'existe plus.
- **Lectures :** les mêmes, mais par passages de 12 (et de 8 pour la RTX seule).
- **Mémoire disponible :** 12,7 Go.
- **Le processeur**, chronométré comme chaîne :
  - encodage x264 : 184 Mpx/s ;
  - décodage HEVC 10 bits : 680 Mpx/s, soit 3,4 fois le temps réel pour Interstellar et 4,6 fois pour Forrest ;
  - décodage HEVC 8 bits : 892 Mpx/s ;
  - décodage H.264 : 1 289 Mpx/s.

| Mode | Lectures servies | Durée pour 30 s, chacune | Pic de mémoire de la RTX |
|---|---|---|---|
| Une seule carte, hybride éteint | **5** sur 12, toutes sur la RTX | 4,5 à 10,0 s | 3 208 Mo |
| Toutes les cartes, hybride éteint, 3 passages | **9** sur 12 à chaque fois : 4 sur l'iGPU, 5 sur la RTX | iGPU 20,3 à 26,4 s (1,14 à 1,48×) ; RTX 7,9 à 10,9 s (2,8 à 3,8×) | 3 098 à 3 228 Mo |
| Toutes les cartes, hybride allumé (règle finale) | **9** sur 12 : les mêmes, aucun hybride | les mêmes | 3 126 Mo |
| Une seule carte, hybride allumé (le chemin de `main`), 8 demandées | **8** : 5 sur la RTX, 3 au-delà (1 hybride et 2 sur le processeur seul, d'après le code : le banc ne les distingue pas) | RTX 5,4 à 10,0 s ; **les 3 au-delà 28,1 à 34,3 s (0,87 à 1,07×)** | 3 432 Mo |
| RTX seule en mode placé (iGPU coupé), hybride allumé, 2 passages de 8 | **7** : 5 sur la RTX, 2 en hybride | RTX 6,1 à 11,4 s ; hybrides 17,3 à 19,8 s (1,52 à 1,74×) | 3 668 Mo |

La 10e lecture est refusée à cause de la charge : la RTX en est à 5 conversions et l'iGPU à 3,5 charges. Deux fois, c'est la mémoire de la carte qui l'a refusée. Le processeur seul ne suivrait pas à côté des 9.

**Le mode hybride, recalé :**
- **Sa prévision ne compte plus que le décodage.** L'ancienne comptait la conversion entière sur le processeur, x264 compris ; elle refusait même le premier hybride, que `main` mesure à 2,5 fois le temps réel à côté de 5 conversions sur la RTX.
- **Ce que pèse chaque conversion déjà en cours :**
  - une conversion sur une carte dédiée pèse 0,1 sur un hybride : avec 2 hybrides, ils tiennent 1,5 à 1,74 fois le temps réel ;
  - une conversion sur l'iGPU pèse 1. Avec 4 conversions sur l'iGPU et 5 sur la RTX, 2 hybrides sur la RTX tombaient à 0,47 à 0,56 fois le temps réel (53 à 67 s pour 30 s). Le processeur et l'iGPU puisent dans la même mémoire vive.
- **Jamais d'hybride sur un iGPU.** Sa place est celle de toute la puce, pas seulement de son décodeur. Deux hybrides sur la Vega pleine tournaient à 0,48 à 0,59 fois le temps réel et ralentissaient ses propres conversions (22 à 28 s au lieu de 20 à 26).
- **Le chemin à une seule carte** sert 8 lectures, mais les 3 au-delà de la carte ne suivent pas (0,87 à 1,07×). D'après le code, ce sont 1 hybride (`HybridMax` de la RTX : 1) et 2 conversions sur le processeur seul (`cpuSpec`) ; mon banc ne lit pas la différence. La prévision par le décodage remplacerait utilement le quart des processeurs dans ce chemin (feuille de route V2).

### N100 : le confinement des moteurs perdait QSV (2026-11-29)

Sur le N100, `main` restait 16 à 19 % derrière Jellyfin QSV en t30, alors que la 0.1.0 (lancée sans confinement) le battait. **Les chaînes vidéo, seules, sont à égalité :** 30 s de Heart 4K SDR → 1080p, vidéo seule, meilleur de trois, Jellyfin 3,73-3,76 s avec son FFmpeg et sa commande, nous 3,68-3,77 s ; décodage seul 1,97 s contre 1,93 s.

La commande du serveur, relevée par `ps` pendant un passage du banc, encodait en `h264_vaapi`, et la détection disait `"encoder_qsv":false`. Cause : `protoflix module-exec`, qui confine FFmpeg, remplaçait tout l'environnement par `HOME`, `TMPDIR` et `PROTOFLIX_MODULE_FD`. FFmpeg perdait `LIBVA_DRIVERS_PATH` et `ONEVPL_SEARCH_PATH` : libva prenait l'iHD 26.1 d'Ubuntu au lieu du nôtre, et oneVPL ne trouvait pas son runtime (« Error creating a MFX session: -9 »). Le test de QSV ratait, le serveur restait en VA-API.

Commandes complètes du serveur sur 30 s de Heart (vidéo, son 5.1 et HLS), meilleur de trois, temps processeur de ce passage :

| | Durée | Processeur |
|---|---|---|
| ProtoFlix, la commande du serveur (`h264_vaapi`) | 4,04 s | 6,02 s |
| sans le son | 4,21 s | 3,04 s |
| son copié | 4,18 s | 3,06 s |
| sans `-readrate` | 4,03 s | 6,17 s |
| segments TS de 3 s (comme Jellyfin) | 4,03 s | 6,07 s |
| **`h264_qsv`** | **3,69 s** | 5,77 s |
| `h264_qsv`, sans le son | 3,73 s | 3,07 s |
| son seul, notre `aac` 5.1 à 640 kb/s | 1,73 s | 2,76 s |
| Jellyfin, sa commande (`h264_qsv`, `libfdk_aac`, TS de 3 s) | 3,76 s | 4,79 s |
| son seul, `libfdk_aac` 5.1 à 640 kb/s | 0,99 s | 1,14 s |

Le son tourne à côté de la vidéo et ne change pas la durée ; il coûte 2,8 s de processeur contre 1,1 s pour fdk. `-readrate` et le conteneur ne changent rien.

**Corrigé :** un moteur (`--engine`) garde ces deux variables, vérifiées par `mediaexec.VADriversEnv` comme le fait le service média : seuls les pilotes à côté du programme et ceux de la distribution passent, et rien d'autre de l'appelant (`enter_linux.go`, `TestEngineKeepsItsDrivers`, passé sur le N100). Le serveur choisit de nouveau QSV et notre pilote. Banc complet, deux passages, mêmes extraits :

| | premier (s) | t30 (s) | depuis la demande (s) | sauts (s) | Jellyfin QSV, depuis la demande (s) |
|---|---|---|---|---|---|
| Heart 4K SDR | **0,31-0,32** | 3,47-3,49 (avant 3,84) | **3,79-3,81** | 0,27-0,33 | 4,32 |
| Interstellar 4K HDR10 | **0,52** | 5,02 (avant 5,45) | **5,54** | 0,63-0,65 | 6,50 |
| Forrest 4K HDR10 | **0,49** | 4,27-4,28 | **4,76-4,77** | 0,51-0,65 | 4,80 |
| Parfaits 1080p (son seul) | **0,27** | 1,49 | 1,76 | 0,30-0,33 | **1,66** |

Processeur pendant t30 : Heart 5,9 s, Interstellar 8,5 s, Forrest 3,8 s (son copié), Parfaits 2,4 s. Mémoire des programmes au pic : 19 à 113 Mo. Forrest utilisait déjà QSV : son plafond est notre filtre de tons à pic dynamique, plus coûteux que `tonemap_vaapi` d'Intel mais meilleur (plus haut). Il reste un retard, Parfaits, où seul le son est converti : c'est la vitesse de notre `aac` face à fdk.

**Le disque aussi, sans root.** Le service utilisateur n'a pas de contrôleur `io`, donc pas d'`io.stat`. `banc_portable.py` additionne alors `read_bytes` (`/proc/<pid>/io`) de chaque processus du groupe, relevé toutes les 100 ms (un processus qui s'arrête perd au plus ses 100 dernières ms). Le cache des extraits est vidé avant chaque demande (`posix_fadvise`), donc ce sont de vraies lectures, sur un SSD SATA (AirDisk 512 Go). Contrôle : Heart fait 226 Mo pour 122 s, soit 56 Mo pour 30 s ; le banc mesure 58,8 et 58,4 Mo selon le passage (58,6 Mo en moyenne, tableau ci-dessous).

Les deux serveurs l'un après l'autre, deux passages chacun (`run_disque.sh`), de la demande à la fin des 30 premières secondes :

| | ProtoFlix : premier · t30 · total | Jellyfin QSV : premier · t30 · total | Sauts, ProtoFlix · Jellyfin | Disque lu (Mo, Mo/s), ProtoFlix · Jellyfin | Mémoire des programmes, ProtoFlix · Jellyfin | Débit du flux (Mb/s), ProtoFlix · Jellyfin |
|---|---|---|---|---|---|---|
| Heart 4K SDR | **0,30-0,32** · 3,46-3,48 · **3,78** | 1,00-1,04 · 3,21-3,26 · 4,25 | **0,27-0,33** · 1,03-3,04 s | 58,6 (15,5) · 65,4 (15,3) | **67-68** · 157-158 Mo | 13,6 · 14,0 |
| Interstellar 4K HDR10 | **0,51-0,53** · 5,00-5,01 · **5,52** | 1,50-1,52 · 4,86-4,87 · 6,37 | **0,63-0,65** · 1,54-4,29 s | 23,6 (4,2) · 26,1 (4,1) | **111-113** · 270 Mo | 6,4 · 10,9 |
| Forrest 4K HDR10 | **0,49** · 4,34 · 4,83 | 1,20-1,21 · 3,58-3,60 · **4,80** | **0,51-0,65** · 1,14-3,66 s | 16,2 (3,4) · 17,5 (3,6) | **97-99** · 250-252 Mo | 4,2 · 9,9 |
| Parfaits 1080p (son seul) | **0,26-0,28** · 1,49 · 1,76 | 0,70-0,96 · 0,75-0,91 · **1,45-1,87** | **0,30-0,33** · 0,33-1,02 s | 23,0 (13,0) · 27,6-28,9 (15,4-19,0) | **19-20** · 24 Mo | 6,9 · 8,6 |

**N100 : la chaîne HDR étape par étape, et une image d'avance pour nos tons** (2026-11-29). 30 s de Forrest 4K HDR10, notre FFmpeg, meilleur de trois, durée cumulée :

| Étape | Durée |
|---|---|
| Décodage seul | 2,02 s |
| + réduction (`scale_vaapi` en P010) | 2,18 s |
| + import dans Vulkan (`hwmap`) | 2,54 s |
| + nos tons, pic fixe | 3,60 s |
| + nos tons, pic dynamique | 4,10 s |
| + attente de la carte à chaque image (`vaapi_out`, retour à VA-API) | 4,54 s |
| chaîne complète, `h264_vaapi` | 4,53 s |
| chaîne complète, `h264_qsv` (avec la copie `scale_vaapi=format=nv12`) | 4,59 s |
| `tonemap_vaapi` d'Intel + `h264_qsv`, comme Jellyfin | 4,45 s |

L'encodeur tourne à côté et ne coûte presque rien. Seule, la chaîne de Jellyfin n'est pas plus rapide : l'écart sur Forrest vient de nos tons. Leurs 2,36 s se répartissent ainsi : l'import de chaque surface 0,36 s, le calcul 1,06 s (9 puissances par pixel), la mesure du pic 0,5 s, et l'attente 0,45 s. Repère : `scale_vulkan`, qui lit toute la 4K pour la réduire, ne coûte que 0,07 s de plus que l'import seul.

**L'attente :** avec `vaapi_out`, le filtre attendait la carte après chaque image avant de la rendre, et le décodage de l'image suivante ne pouvait pas avancer. Maintenant il garde l'image écrite et la rend une fois la suivante lancée sur la carte ; la dernière sort à la fin du flux (`request_frame`). Mêmes images, MD5 image par image identiques (240 sur 240, Forrest et Interstellar, 10 s). Chaîne du serveur avec QSV, 30 s, meilleur de cinq, en alternance :

| | Avant | Une image d'avance |
|---|---|---|
| Forrest 4K HDR10 | 4,56 s | **4,23 s** (−7 %) |
| Interstellar 4K HDR10 | 5,54 s | **5,38 s** (−3 %) |

Fusionner la mesure et les tons dans une seule soumission serait pire : lire la mesure de l'image précédente obligerait alors à attendre ses tons.

**L'import, gardé (patch `0024`).** FFmpeg importait chaque surface VA-API dans Vulkan à chaque image : export DMA-BUF, `vkCreateImage`, import de la mémoire, liaison, sémaphore, puis destruction au démappage. `vulkan_map_from_vaapi` garde maintenant l'image de chaque surface, avec une clé : le contexte de surfaces source, l'identifiant, les drapeaux, et le format, le pas et le modificateur du tampon. Au retour de la surface, il remet l'état d'un import neuf (disposition `UNDEFINED`, famille `EXTERNAL`). La synchronisation par fichier de sync DMA-BUF reste faite à chaque image. Les images gardées sont libérées avec le contexte de trames. Mêmes images (MD5 image par image, 240 sur 240). Chaîne du serveur avec QSV, 30 s, meilleur de cinq, face à la version à une image d'avance :

| | Une image d'avance | + import gardé |
|---|---|---|
| Forrest 4K HDR10 | 4,29 s | **3,92 s** (−8,5 %) |
| Interstellar 4K HDR10 | 5,38 s | 5,35 s |

Dans le serveur (un passage du banc, aucune conversion en erreur, sauts de 0,27 à 0,64 s), Forrest passe de 4,34 à **3,60 s** en t30, autant que Jellyfin (3,58 à 3,60 s) avec un flux deux fois plus léger. Depuis la demande, il faut **4,07 s** pour 30 s de film, contre 4,80 s chez Jellyfin. Heart 3,49 s et Interstellar 5,03 s ne bougent pas : leur limite est ailleurs.

**Le débit pur, à armes égales.** Le t30 du banc part de la fin du premier segment. Jellyfin met une seconde à le servir, et son FFmpeg a déjà encodé d'avance pendant ce temps : son t30 en est flatté. À armes égales, chaque serveur avec sa propre commande complète (vidéo, son, HLS), seule, sur 30 s, meilleur de trois (`bench/fair_n100.py`). Pour ProtoFlix, la commande relevée dans le serveur (QSV, une image d'avance, import gardé) ; pour Jellyfin 12.4, celle de son journal (QSV, `tonemap_vaapi`, `libfdk_aac`) :

| | ProtoFlix | Jellyfin |
|---|---|---|
| Heart 4K SDR | **3,68 s** | 3,72 s |
| Interstellar 4K HDR10 | **5,38 s** | 5,67 s |
| Forrest 4K HDR10 | **3,95 s** | 4,28 s |

Sur le N100, ProtoFlix convertit maintenant aussi vite que Jellyfin ou plus vite, sur les trois films 4K, avec nos tons à pic dynamique et notre débit qui suit l'image.

Pic du service entier (avec le cache des fichiers) : ProtoFlix 86 à 520 Mo, Jellyfin 247 à 1 123 Mo. Processeur pendant t30 : à peu près le même (Heart 5,8-5,9 s contre 4,8-5,3, Interstellar 8,5-8,6 contre 8,3-8,8). Forrest reste à égalité, avec un flux deux fois plus léger que celui de Jellyfin (notre débit suit l'image).

**N100 : où va le processeur avec le nouvel AAC** (`bench/cpusplit_n100.py`, commande du serveur pour 30 s de Heart, meilleur de trois) :

| | Avant l'AAC (`0021` à `0023`) | Avec `0025` à `0030` |
|---|---|---|
| Vidéo seule (QSV, HLS) | 3,00 s | 3,00 s |
| Son seul (AAC 5.1, 640 kb/s) | 2,78 s (1,75 s de durée) | 3,02 s (1,08 s) |
| Les deux | 5,76 s | **7,80 s** |

Jellyfin, sa commande complète : 4,79 s, dont environ 1,2 s pour `libfdk_aac` ; sa vidéo seule environ 3,6 s, la nôtre 3,00 s. Le surplus vient des fils AAC (`0028` à `0030`), qui disputent les 4 cœurs à la vidéo.

Essai écarté : mettre les fils au repos en fin de trame quand la précédente s'était fait attendre (un patch `0031`, même son, 136 sur 136). Il n'a rien changé : 7,85 s contre 7,76. Dans la commande complète, FFmpeg envoie le son par rafales, et les trames ne se font pas attendre.

**Ce qui marche : un seul fil pour le son quand la vidéo est convertie** (`bench/athreads_n100.py`, même commande, meilleur de trois) :

| Fils de l'AAC | Commande complète : durée · processeur | Son seul : durée · processeur |
|---|---|---|
| au choix de l'encodeur | 3,68 s · 7,88 s | 1,08 s · 3,08 s |
| 4 | 3,68 s · 7,76 s | 1,08 s · 3,05 s |
| 3 | 3,69 s · 7,19 s | 1,10 s · 2,64 s |
| 2 | 3,69 s · 5,78 s | 1,23 s · 2,25 s |
| 1 | 3,69 s · **4,71 s** | 1,63 s · 1,82 s |

Quand la vidéo est convertie, c'est elle qui donne le rythme : la durée ne bouge pas, et le processeur descend à 4,71 s, sous les 4,79 s de Jellyfin. Le serveur ajoute donc `-threads:a 1` quand il convertit aussi la vidéo (`Args`, `ffmpeg.go`). Quand il la copie (Parfaits), le son est ce que le client attend, et l'AAC garde tous ses fils.

**Le N100 avec le serveur de `main` (0597ada4 : nouvel AAC, son sur un fil quand la vidéo est convertie)**, banc complet, deux passages, aucune conversion en erreur. Premier segment · t30 · total, sauts, processeur pendant t30, mémoire des programmes :
- Parfaits (son seul) : 0,22-0,23 · 0,93-0,94 · **1,15-1,17 s**, sauts 0,27-0,28 s, 2,5-2,6 s, 19 Mo.
- Heart 4K SDR : 0,30-0,32 · 3,44-3,45 · **3,74-3,77 s**, sauts 0,27-0,33 s, **4,4-4,5 s** (Jellyfin 4,8-5,3), 68 Mo.
- Interstellar 4K HDR10 : 0,52 · 5,00-5,03 · **5,52-5,55 s**, sauts 0,63-0,65 s, **6,9-7,0 s** (Jellyfin 8,3-8,8), 113 Mo.
- Forrest 4K HDR10 : 0,47 · 3,60 · **4,07 s**, sauts 0,49-0,62 s, **3,7 s** (Jellyfin 4,7-4,9), 98-99 Mo.

Disque lu : 23,2 · 58,1-58,2 · 23,8 · 16,2 Mo.

**À armes égales, avec le processeur et la mémoire** (`bench/fair_n100.py`). Chaque commande complète seule, 30 s, meilleur de trois. Chaque passage tourne dans un enfant à part : `ru_maxrss` y est le pic de cette commande seule.

| | ProtoFlix : durée · processeur · mémoire | Jellyfin 12.4 |
|---|---|---|
| Heart 4K SDR | **3,68 s · 4,53 s · 96 Mo** | 3,73 s · 5,09 s · 197 Mo |
| Interstellar 4K HDR10 | **5,39 s · 6,66 s · 182 Mo** | 5,67 s · 8,92 s · 369 Mo |
| Forrest 4K HDR10 | **3,94 s · 3,47 s · 169 Mo** | 4,26 s · 4,98 s · 337 Mo |

Sur le N100, ProtoFlix est devant partout, à armes égales : plus rapide, moins de processeur, la moitié de la mémoire.

**x264 sur le N100**, seul, 6 s de Heart déjà en 1080p (sans perte), 4 fils, trois passages en alternance : `subme=4` 4,10-4,11 s, `subme=3:trellis=1:me=dia` **3,88-3,92 s**, soit 5 % plus vite.

### Le processeur seul, à VMAF égal (2026-11-29)

Travail d'un agent sur le portable (Ryzen 5 5600H), banc `bench/cpu_vmaf.py`. Qualité : 12 scènes de 10 s, 3 par extrait de `/opt/pf/banc-films`, préparées comme le serveur et gardées sans perte (FFV1), `vmaf_v0.6.1` du FFmpeg de banc (`/opt/pf/banc-vmaf`). Les 12 scènes sont toutes à leur plafond de débit avec le réglage actuel : seul compte le rendement de x264 à débit fixe. Durées : commande complète du serveur, 30 s, médiane de 5, en alternance.

| Réglage (CRF 15, plafond) | Débit | ΔVMAF moyen / 5 % pires | Pire scène | Heart · Forrest · Interstellar · Parfaits |
|---|---|---|---|---|
| `subme=4` (actuel) | — | — | — | 10,54 · 9,82 · 11,69 · 6,48 s |
| `subme=3:trellis=1:me=dia` | +1,5 % | **+0,44 / +1,07** | +0,17 / −0,28 | **−5,3 % · −3,5 % · −3,2 % · −9,7 %** |
| `subme=3:trellis=1` | +1,2 % | +0,45 / +1,20 | +0,16 / +0,15 | −2,8 % · −3,1 % · −1,5 % · −5,7 % |
| `subme=2:trellis=1` | +0,9 % | +0,27 / +0,52 | −0,02 / −0,40 | −7 % · −7 % |
| `subme=2:trellis=1:me=dia` | +0,6 % | +0,24 / +0,31 | −0,02 / −1,47 | −10 % · −10 % |
| `subme=2` (veryfast seul) | −0,4 % | −0,24 / −0,54 | −0,45 / −1,30 | 9,32 · 9,13 s |
| les réglages de Jellyfin à CRF 15 | | −1,00 / −1,80 | jusqu'à −2,4 / −4,3 | |

Durées absolues de `subme=3:trellis=1:me=dia` (même banc, 30 s, commande complète du serveur, médiane de 5) : Heart 9,98 s (105 s de processeur), Forrest 9,48 s (93 s), Interstellar 11,32 s (115 s), Parfaits 5,85 s (54,7 s). Jellyfin 12.4, sur la même machine et dans son propre serveur, sert les 30 premières secondes de Heart en 6,73 s (t30 du banc, section « Tout ce que coûte une lecture, sur le portable »).

**Face à l'encodage de Jellyfin, scène par scène** (`bench/jfq.py`, portable). Mesure de l'étape A : chaque logiciel est noté contre sa propre image juste avant l'encodage. Pour Jellyfin, c'est son FFmpeg (`scale`, `tonemapx` en HDR, gardé sans perte), puis son x264 tel que dans son journal : `veryfast`, CRF 23, son plafond (11,36 Mb/s pour Heart, 8,39 pour Forrest, 8,78 pour Interstellar), `subme=0:me_range=16:rc_lookahead=10:me=hex`, une image clé toutes les 3 s. Pour ProtoFlix, ce sont les résultats du banc ci-dessus (CRF 15, notre plafond). Mêmes 9 scènes de 10 s, `vmaf_v0.6.1`. Parfaits n'y est pas : les deux serveurs en copient la vidéo. Débit fait (kb/s), VMAF moyen / 5 % pires :

| Scène | Jellyfin | ProtoFlix, réglage actuel | ProtoFlix, `subme=3:trellis=1:me=dia` |
|---|---|---|---|
| heart-10 | 1 883 · 88,77 / 85,48 | 7 684 · 94,97 / 92,45 | 7 967 · **95,38 / 92,99** |
| heart-50 | 6 172 · 92,63 / 85,87 | 8 473 · 95,79 / 82,73 | 8 583 · **96,73 / 86,29** |
| heart-90 | 2 518 · 90,80 / 84,05 | 7 720 · 98,57 / 93,85 | 8 029 · **98,77 / 94,46** |
| forrest-10 | 1 680 · 89,91 / 86,32 | 3 660 · 96,39 / 93,61 | 3 687 · **96,67 / 94,44** |
| forrest-50 | 1 699 · 92,02 / 84,51 | 3 739 · 97,70 / 92,39 | 3 749 · **98,02 / 93,18** |
| forrest-90 | 1 488 · 89,94 / 85,88 | 3 666 · 96,23 / 92,77 | 3 731 · **96,69 / 93,65** |
| inter-10 | 2 546 · 94,75 / 90,54 | 3 704 · 98,15 / 94,43 | 3 730 · **98,51 / 95,24** |
| inter-50 | 961 · 92,03 / 89,81 | 3 509 · 96,19 / 95,38 | 3 572 · **96,36 / 95,10** |
| inter-90 | 1 590 · 92,67 / 89,37 | 3 602 · 96,39 / 93,44 | 3 652 · **96,83 / 94,48** |

Avec `me=dia`, ProtoFlix passe au-dessus de Jellyfin sur chaque scène, en moyenne comme sur les pires images. Le réglage actuel, lui, passait sous Jellyfin sur les pires images de heart-50 (82,73 contre 85,87). Notre débit est plus élevé : il suit l'image, et s'arrête à celui de la source. C'est la condition que l'utilisateur avait posée à `me=dia` : retenu.

`trellis=1` rend +0,5 en moyenne et +1,3 sur les pires images à débit égal : de quoi retirer un cran de `subme`, et la plupart de son coût. Écartés : `subme=1`, `rc-lookahead` 5 ou 20, `mbtree=0`, `8x8dct=0`, `b-adapt=0`, `partitions=i8x8,i4x4` (chacun perd ailleurs) ; `aq-mode` 0 ou 2 et `psy=0`, que VMAF ne sait pas juger (aplats, bandes). Le partage des fils (6 au décodeur, 2 aux filtres, 12 à x264) est déjà le bon ; notre décodeur HEVC est 8 à 10 % plus rapide que celui de Jellyfin ; swscale en mode précis ne gagne rien sur zscale. L'avance de Jellyfin vient de `subme=0` : impossible à rattraper sans perdre en image. Choix de l'utilisateur : `subme=3:trellis=1:me=dia`, à condition que l'image reste meilleure que celle de Jellyfin (tableau ci-dessous). **Retenu dans le serveur** (`x264Settings[0]`, 2026-11-29). Sur le N100 : 5 % plus vite (plus bas). Sur le Xeon d'OVH, cœurs 4 et 5 seulement, 6 s de Heart en 1080p sans perte, x264 à 2 fils : mesures inutilisables. Au premier essai (décodeur sans limite), `subme=4` prenait 35-38 s et le nouveau réglage 33, 188 et 195 s. Au second (décodeur sur 1 fil), `subme=4` prenait 107-132 s et le nouveau 46-50 s. La production de Klarvi tourne sur cette machine (charge 1,4 à 2,5), et elle n'est pas fiable pour la vitesse : rien n'y montre le nouveau réglage plus lent. Le Pixel 6 n'est pas mesuré : sa prévision au démarrage (`softwareMaxHeight`) chronomètre le réglage tel qu'il est, et prend un réglage plus rapide s'il ne suit pas.

### La RTX à armes égales (2026-11-29)

Chaque commande complète seule, 30 s, médiane de 5, en alternance (`bench/fair_rtx.py`) ; ProtoFlix avec le nouvel AAC, Jellyfin 12.4 avec la sienne (`p1`, `scale_cuda` bilinéaire, `tonemap_cuda`, `libfdk_aac`) :

| | ProtoFlix | Jellyfin |
|---|---|---|
| Heart 4K SDR | 1,73 s (2,58 s de processeur) | **1,60 s** (1,40 s) |
| Interstellar 4K HDR10 | 2,43 s (3,64 s) | **1,99 s** (1,65 s) |
| Forrest 4K HDR10 | 1,94 s (0,72 s) | **1,60 s** (0,62 s) |

Étape par étape (médiane de 3), Forrest · Interstellar : décodage NVDEC 1,45 · 1,82 s ; + Lanczos 1,62 · 2,02 (bilinéaire 1,52 · 1,89) ; + nos tons à pic dynamique 1,64 · 2,06 ; chaîne du serveur en `p4` **1,94 · 2,48** ; en `p3` 1,74 · 2,15 ; en `p1` 1,71 · 2,15. L'écart vient de `p4`, que le serveur prend sous 12 Mb/s parce que `p3` y perd 0,8 à 2,5 points sur les pires images (plus haut) ; nos films HDR partent à 3,5 et 5,4 Mb/s, le débit de leur source. Options de NVENC en `p4` sans effet sur la durée : `-surfaces 32`, `-delay 0`, `-async_depth 8`, `-refs 1`, `-b_ref_mode disabled`, `-multipass disabled` ; `-bf 0` 1,85 s. En `p3` : `-multipass qres` 2,13 s, `fullres` 1,96 s, `-rc-lookahead 20` 1,83 s, `-bf 3` 1,76 s.

**`p3` avec une avance ne remplace pas `p4`** (`encoder-settings.sh`, les 8 scènes qui ont choisi `p4`, 4 Mb/s, VMAF moyen / 5 % pires). `p3 -rc-lookahead 20` égale ou dépasse `p4` sur six scènes (heart-c +1,5 / +4,4). Mais sur heart-a, il perd 1,78 point sur les pires images (95,10 / 90,81 contre 95,19 / 92,59), et 0,37 sur inter-b. Avec `-rc-lookahead 32`, heart-a perd encore 1,16. Le serveur garde `p4` sous 12 Mb/s : l'écart restant avec Jellyfin sur la RTX est le prix de l'image à bas débit.

### N100 : combien de spectateurs à la fois (2026-11-29)

`bench/multi_n100.py`. Chaque serveur avec sa commande complète (vidéo, son, HLS ; ProtoFlix de `main` 0597ada4, Jellyfin 12.4 en QSV), n copies lancées ensemble sur 30 s du même film 4K, de 3 en montant, jusqu'à ce que la plus lente passe sous le temps réel. Entre deux paliers, attente du processeur sous 60 °C. Vitesse de la plus lente · processeur de toutes · mémoire prise au système (`MemAvailable`) · température du processeur (`x86_pkg_temp`) au départ → au pic · fréquence moyenne des cœurs :

| Film, spectateurs | ProtoFlix | Jellyfin |
|---|---|---|
| Heart 4K SDR, 3 | 2,74× · 19,1 s · 831 Mo · 45 → 61 °C · 1 359 MHz | 2,75× · 19,6 s · 1 279 Mo · 60 → 63 °C · 957 MHz |
| Heart, 5 | 1,66× · 33,2 s · 1 406 Mo · 56 → 63 °C | 1,66× · 32,3 s · 2 118 Mo · 56 → 66 °C |
| Heart, 8 | **1,04×** · 54,9 s · 2 241 Mo · 59 → 70 °C | **1,03×** · 50,8 s · 3 455 Mo · 62 → 69 °C |
| Heart, 9 | 0,92× | 0,92× |
| Interstellar 4K HDR10, 3 | 1,87× · 29,0 s · 1 425 Mo · 61 → 64 °C | 1,78× · 27,9 s · 2 676 Mo · 57 → 66 °C |
| Interstellar, 5 | **1,12×** · 49,1 s · 2 331 Mo · 55 → 68 °C | **1,08×** · 47,8 s · 4 487 Mo · 59 → 69 °C |
| Interstellar, 6 | 0,93× | 0,90× |
| Forrest 4K HDR10, 3 | 2,55× · 12,7 s · 1 215 Mo · 62 → 68 °C | 2,45× · 14,9 s · 2 372 Mo · 58 → 66 °C |
| Forrest, 5 | 1,54× · 21,1 s · 2 040 Mo · 52 → 69 °C | 1,47× · 25,4 s · 3 937 Mo · 59 → 69 °C |
| Forrest, 7 | **1,10×** · 28,7 s · 2 886 Mo · 56 → 71 °C | **1,05×** · 36,5 s · 5 531 Mo · 60 → 73 °C · 810 MHz |
| Forrest, 8 | 0,96× | 0,92× |

Autant de spectateurs que Jellyfin au-dessus du temps réel (8 en SDR, 5 sur Interstellar, 7 sur Forrest), un peu plus vite à chaque palier, avec environ la moitié de la mémoire (et sur Forrest, un cinquième de processeur en moins) : la limite commune est le moteur vidéo de la carte Intel. Le processeur reste entre 61 et 71 °C au pic, et la fréquence ne baisse pas avec la charge : pas de freinage thermique.

### Pixel 6 : ProtoFlix face au Jellyfin modifié de l'utilisateur (2026-11-29)

Travail d'un agent, en lecture seule côté Jellyfin et `protoflix-test`. Le FFmpeg de chaque serveur est lancé à part sur les extraits du banc, 30 s, `-f null`, en alternance, médiane de 5. Notre commande vient de la ligne `ARGS` du banc du serveur, compilé pour arm64 (MFC, `scale_g2d`, `h264_v4l2m2m`). Celle de Jellyfin vient de son enveloppe `/usr/lib/pixel-server/video/jellyfin-ffmpeg`, un script qui réécrit la commande et note les deux versions dans `/var/log/pixel-server/jellyfin-ffmpeg.log` : on a repris les arguments de vrais films du même genre. Ses débits sont calculés depuis son code (`GetVideoBitrateParamValue`, plafond de 20 Mb/s du correctif 0005), pas relevés. Personne ne regardait. Processeur de 52 à 54 °C au départ de chaque passe.

| Extrait | ProtoFlix : durée · processeur · mémoire | Jellyfin |
|---|---|---|
| Forrest 4K HDR10 (notre son copié ; Jellyfin le convertit en stéréo 256k) | 5,97 s · **4,12 s** · 498 Mo | 6,00 s · 8,12 s · 511 Mo |
| Heart 4K SDR (nous : AAC 5.1 640k ; Jellyfin : stéréo 256k `fast`) | 6,69 s · 8,59 s · 320 Mo | 6,79 s · **8,25 s** · 329 Mo |
| Interstellar 4K HDR10 (idem) | 7,85 s · 13,52 s · 662 Mo | 7,84 s · **11,79 s** · 671 Mo |
| Parfaits 1080p (image copiée, son seul) | 3,00 s · 3,67 s · 38 Mo | **0,64 s · 1,12 s** · 46 Mo |

La durée est la même : le MFC donne le rythme. Pour l'image seule (Forrest), la nôtre coûte deux fois moins de processeur. Notre son, lui, coûte cher sur ARM. 30 s de 5.1 à 640 kb/s prennent 3,0 à 3,3 s (3,4 à 5,5 s de processeur) avec notre AAC sur un fil, contre 0,9 à 1,2 s pour Jellyfin en 5.1 (`-aac_coder fast`) et 0,5 à 0,7 s en stéréo 256k. Sur le Pixel, `-aac_coder fast` de notre FFmpeg fait 1,11 s, et twoloop 8,86 s. Nos accélérations de l'AAC (le treillis vectorisé) ne sont branchées que sur x86 : sur ARM, c'est le C générique. Leur portage en NEON est en cours. Le gros cœur X1 monte à 64-68 °C pendant nos passes, contre 58-60 °C pour Jellyfin.

### Le portable à armes égales, et combien de spectateurs (2026-11-30, nuit)

`bench/fair_laptop.py` sur le Ryzen 5 5600H (RTX 3050 4 Go, Radeon Vega). La commande complète de chaque serveur : la nôtre est la ligne `ARGS` de `banc-main.test` (main de 21:42, AAC `0025` à `0030`, x264 `subme=3:trellis=1:me=dia`) ; celle de Jellyfin 12.4 vient de son journal, sa sortie HLS remplacée par `-f null`. 30 s de chaque film 4K, seule (médiane de 3), puis n copies ensemble, de 2 en montant, jusqu'à ce que la plus lente passe sous le temps réel. Avant chaque passe, attente de Tctl sous 60 °C. Jellyfin n'a pas de commande relevée sur la Radeon.

Seule : durée · processeur · mémoire de la commande (· mémoire de la carte pour la RTX) :

| Chemin, film | ProtoFlix | Jellyfin |
|---|---|---|
| Processeur, Heart 4K SDR | 9,85 s · 102 s · 582 Mo | **7,46 s** · 80 s · 707 Mo |
| Processeur, Interstellar 4K HDR10 | 11,74 s · 120 s · 925 Mo | **10,90 s** · 113 s · 1 172 Mo |
| Processeur, Forrest 4K HDR10 | 9,59 s · 93 s · 752 Mo | **8,77 s** · 90 s · 979 Mo |
| RTX, Heart | 1,82 s · 1,77 s · 253 Mo · **367 Mo** | **1,73 s** · 1,53 s · 231 Mo · 431 Mo |
| RTX, Interstellar | 2,53 s · 2,20 s · 342 Mo · **670 Mo** | **2,12 s** · 1,85 s · 269 Mo · 826 Mo |
| RTX, Forrest | 2,02 s · 0,76 s · 290 Mo · **579 Mo** | **1,69 s** · 0,70 s · 239 Mo · 685 Mo |
| Radeon, Heart | 5,17 s · 2,4 s · 54 Mo | — |
| Radeon, Interstellar | 7,47 s · 3,1 s · 64 Mo | — |
| Radeon, Forrest | 5,67 s · 0,79 s · 52 Mo | — |

Spectateurs au-dessus du temps réel (vitesse de la plus lente au dernier palier tenu) :

| Chemin, film | ProtoFlix | Jellyfin |
|---|---|---|
| Processeur, Heart | 3 (1,04×) | **4** (1,03×) |
| Processeur, Interstellar | 2 (1,32×) | 2 (1,46×) |
| Processeur, Forrest | 3 (1,09×) | 3 (1,21×) |
| RTX, Heart | 8 (2,33×), dernier palier essayé | 8 (2,59×) |
| RTX, Interstellar | **5** (2,58×) ; à 6, deux échouent | 4 (4,15×) ; à 5, toutes échouent |
| RTX, Forrest | **6** (2,75×) ; à 7, cinq échouent | 5 (4,16×) ; à 6, six échouent |
| Radeon, Heart · Interstellar · Forrest | 5 (1,19×) · 4 (1,01×) · 5 (1,08×) | — |

- **Sur la RTX, la limite est la mémoire de la carte** (4 Go), pas l'encodeur : nos conversions en prennent 15 à 19 % de moins que celles de Jellyfin, ce qui donne un spectateur de plus sur les deux films HDR. Chaque conversion seule reste plus lente (`p4` et Lanczos, plus haut).
- **Moins de surfaces NVENC n'y change rien** : Interstellar, 30 s seules, `-surfaces 8` ou `4` contre le défaut, 666 à 690 Mo de carte dans tous les cas, 2,45 à 2,57 s, même image (MD5 de chaque image). La mémoire va au décodeur 4K et au contexte CUDA.
- **Sur le processeur, l'écart est le prix de l'image.** Jellyfin encode à CRF 23 avec `subme=0:rc_lookahead=10:me=hex` ; nous à CRF 15 plafonné, `subme=3:trellis=1`. Avec ses réglages, même à CRF 15, x264 perd 1,00 point de VMAF en moyenne et 1,80 sur les 5 % pires (plus haut). Les autres pistes (fils, zscale contre swscale, décodeur) ne gagnent rien au-delà du bruit. Nous prenons 18 à 23 % de mémoire de moins.
- **Températures.** Sur le processeur seul, Tctl monte à 90-91 °C pour les deux serveurs, dès une conversion : le 5600H tourne à sa limite. Sur la RTX, la carte passe de 47-53 °C à 60-61 °C à 8 conversions, Tctl reste sous 69 °C. Sur la Radeon, Tctl reste sous 55 °C (49-50 °C sur Heart et Forrest).

### N100 : L'Odyssée en IMAX, HDR10 et Dolby Vision (2026-11-30, nuit)

`bench/banc_portable.py`, deux passes par serveur, ProtoFlix de `main` (21:42) avec notre FFmpeg, Jellyfin 12.4 en QSV. Les deux extraits (120 s à partir de 1 h) sont pour ProtoFlix deux versions d'un même titre, jouées chacune par son `version_id`. Premier segment · 30 s prêtes · trois sauts · processeur · mémoire des programmes · débit du flux · processeur au départ → au pic :

| Extrait | ProtoFlix | Jellyfin |
|---|---|---|
| HDR10 IMAX, 20 Mb/s, AAC 5.1 | **0,48-0,49 s** · 4,68-4,76 s · **0,61-1,08 s** · **4,8-4,9 s** · **111-114 Mo** · 13,2 Mb/s · 45-49 → 46-53 °C | 1,41 s · **4,39-4,43 s** · 1,35-4,37 s · 6,4-6,7 s · 217 Mo · 13,1 Mb/s · 45-47 → 51-52 °C |
| Dolby Vision 8.1 + HDR10+, 6,4 Mb/s, E-AC-3 5.1 | **0,50-0,51 s** · 4,90-4,91 s · **0,65-0,88 s** · **7,0 s** · **114-116 Mo** · 7,6 Mb/s · 49 → 56-58 °C | 1,50-1,51 s · **4,74-4,75 s** · 1,54-4,36 s · 9,8 s · 265 Mo · 11,1 Mb/s · 45-48 → 51-53 °C |

L'image démarre trois fois plus vite, les sauts deux à cinq fois plus vite, avec 28 % de processeur et la moitié de la mémoire en moins. Les 30 s prêtes du banc avantagent Jellyfin, qui encode en avance pendant sa seconde de démarrage (plus haut).

**À armes égales** (`bench/fair_ody_n100.py`) : la commande complète de chaque serveur (vidéo, son, HLS) seule sur 30 s, médiane de 5 en alternance, puis n copies ensemble jusqu'à ce que la plus lente passe sous le temps réel. Entre deux passes, attente du processeur sous 60 °C. Durée · processeur · mémoire de la commande · processeur au départ → au pic, puis spectateurs (vitesse de la plus lente · processeur de toutes · mémoire prise au système · températures) :

| | ProtoFlix | Jellyfin |
|---|---|---|
| HDR10 IMAX, seule | **5,11 s** · **4,11 s** · **182 Mo** · 52 → 58 °C | 5,28 s · 5,02 s · 314 Mo · 49 → 58 °C |
| HDR10, spectateurs | **6**, tout juste (1,00× · 25,4 s · 2 554 Mo · 60 → 68 °C) ; à 5 : 1,20× · 21,2 s · 2 135 Mo | 5 (1,15× · 25,1 s · 3 925 Mo · 60 → 69 °C) ; à 6 : 0,91× |
| Dolby Vision 8.1, seule | **5,31 s** · **6,42 s** · **184 Mo** · 55 → 64 °C | 5,65 s · 8,14 s · 363 Mo · 51 → 63 °C |
| Dolby Vision, spectateurs | 5 (**1,15×** · 40,5 s · **2 374 Mo** · 56 → 71 °C) ; à 6 : 0,96× | 5 (1,08× · 44,3 s · 4 440 Mo · 58 → 69 °C) ; à 6 : 0,89× |

Seule, chaque conversion est 3 à 6 % plus rapide, prend 18 à 21 % de processeur en moins, et moitié moins de mémoire. En HDR10, le N100 tient un spectateur de plus que Jellyfin, tout juste. Au même nombre de spectateurs, nous prenons environ 45 % de mémoire en moins, pour les mêmes températures.

Le pic annoncé par ces deux fichiers est de 97 nits (MaxCLL), et il est vrai : le Y le plus haut de l'extrait, mesuré une image par seconde, est le code 505 sur 1023, soit environ 100 nits. La courbe garde donc un pic de 100 nits : l'image reste celle de la source.

### Pixel 6 : l'AAC en NEON (2026-11-30, nuit)

Travail d'un agent, sur le Pixel en lecture seule pour Jellyfin et `protoflix-test`, personne ne regardait. FFmpeg 9.1 minimal (l'AAC seul), compilé de façon croisée et statique avec le GCC 12.2 de Debian 12, comme `ffmpeg.sh`. 30 s de Heart (E-AC-3 décodé en WAV), médiane de 3, refroidissement à 48 °C ou moins avant chaque passe. Durée / processeur :

| | 9.1 d'origine | `0021`-`0030` | + treillis NEON | + `0031` | + `0032` | `fast` chez nous | `fast` Jellyfin 8.1.3 |
|---|---|---|---|---|---|---|---|
| 5.1 640k, 1 fil | 3,33 / 3,48 s | 2,83 / 2,98 | 1,81 / 1,96 | **1,66 / 1,80** | 1,66 / 1,79 | 0,95 / 1,12 | 1,04 / 1,20 |
| 5.1 640k, fils automatiques | 3,30 / 3,45 | **9,35 / 16,98** | 5,17 / 10,86 | 4,46-5,03 / 9,1-10,2 | **1,22 / 3,34** | 0,95 / 1,10 | 1,04 / 1,19 |
| stéréo 192k, 1 fil | 1,24 / 1,32 | 1,09 / 1,19 | 0,73 / 0,82 | **0,68 / 0,79** | 0,68 / 0,77 | 0,41 / 0,53 | 0,45 / 0,57 |
| stéréo 192k, automatiques | 1,26 / 1,34 | **3,71 / 6,61** | 2,00 / 3,69 | 1,54-1,73 / 2,8-3,2 | **0,51 / 1,28** | 0,45 / 0,56 | 0,43 / 0,53 |

- **Le treillis en NEON** (`codecs/aacenc_trellis_protoflix.c`, 4 voies) prend `vminnmq_f32` sur la chaîne de dépendance. Ce n'est pas `_mm_min_ps` au bit près, mais la sortie n'en dépend pas (la justification est dans le fichier). La variante exacte au bit près (comparaison et mélange) est 13 % plus lente de bout en bout. Le code x86 compilé est identique octet pour octet.
- **`0031`** : le coût seul des livres par paires (7 à 11, échappement compris) en NEON, 8 coefficients à la fois, les sommes dans le même ordre. 8 % de bout en bout ; aucun écart sur 2 millions de bandes au hasard.
- **`0032`** corrige un défaut grave des fils de `0028` sur les processeurs à cœurs inégaux : le planificateur posait les fils d'aide, inactifs entre deux lots, sur les A55, et le fil principal les attendait à chaque lot (trois fois plus lent qu'un seul fil). Les fils d'aide évitent maintenant les cœurs dont la `cpu_capacity` de Linux vaut au plus la moitié de la plus forte (A55 160, A76 498, X1 1024). Si les capacités sont égales ou absentes (x86), rien ne change. Le serveur laisse les fils automatiques au son quand l'image est copiée : sans `0032`, le son seul serait devenu trois fois plus lent sur le Pixel.
- **Même son à l'octet** : 136 fichiers sur 136 (`exact.sh`, 1, 2, 4 fils et automatique), sur le Pixel, à chaque étape ; toutes les sorties ont les MD5 de 9.1 d'origine.
- **Ce qui reste** (profil sur le X1, après `0031`) : l'échappement 24 %, la passe avant du treillis 20 %, puis les livres signés et par quatre, environ 16 % ensemble. Essayés et écartés : deux chaînes de comparaison (0,5 % plus lent), 8 voies en vecteurs de GCC (2 à 3 fois plus lent), les livres par quatre en NEON (plus lents que le C).
- **Températures** : repos 44-45 °C, départ des passes 47-49 °C, pic 59-63 °C sur un fil et avec `0032`, 50-54 °C seulement avec le défaut (les cœurs attendaient à basse fréquence).
- **La construction de production n'auto-vectorise pas** : avec GCC 12, le `configure` de FFmpeg ajoute `-fno-tree-vectorize`. La boucle de `0023` reste donc scalaire dans les programmes livrés, sur x86 aussi ; les mesures du portable, faites avec un GCC plus récent, peuvent s'en écarter.

### Le portable avec L'Odyssée, tous les chemins (2026-11-30, nuit)

`bench/banc_portable.py` sur les six extraits, deux passes par serveur et par chemin (`run_ody.sh` : processeur seul, RTX, Radeon ; ProtoFlix de `main` de 21:42, Jellyfin 12.4, Emby 4.10 sur le processeur seul). Sur la Radeon, Jellyfin répond 500 sur tous les extraits 4K, comme avant. Chaque case donne : premier segment · 30 s prêtes · trois sauts · processeur · mémoire des programmes · débit du flux. Quand les deux passes diffèrent, l'écart est donné.

| Chemin, extrait | ProtoFlix | Jellyfin | Emby |
|---|---|---|---|
| Processeur, Odyssée HDR10 | **1,09-1,17 s** · 14,2 s · **1,5-2,8 s** · 161 s · **796 Mo** · 9,1 Mb/s | 3,29-3,38 s · 10,9-11,1 s · 3,4-10,9 s · 155 s · 1 113 Mo · 4,7 Mb/s | 1,74-1,79 s · **9,5-9,7 s** · 2,9-9,5 s · 118 s · 1 091 Mo · 4,4 Mb/s |
| Processeur, Odyssée DV | **1,29-1,34 s** · 13,5 s · **1,6-2,3 s** · 149 s · **927 Mo** · 7,6 Mb/s | 3,58-3,70 s · 10,3-10,4 s · 3,3-9,4 s · 149 s · 1 227-1 239 Mo · 5,2 Mb/s | 1,89-1,95 s · **9,1-9,3 s** · 2,9-8,3 s · 111 s · 1 150 Mo · 4,5 Mb/s |
| RTX, Odyssée HDR10 | **0,41-0,44 s** · 1,90 s · **0,54-0,88 s** · 0,9-1,0 s · **89-90 Mo** · 13,0 Mb/s | 0,76-0,86 s · **1,50-1,58 s** · 0,41-1,52 s · 1,2-1,3 s · 104-109 Mo · 13,6 Mb/s | — |
| RTX, Odyssée DV | **0,48 s** · 1,97 s · **0,61-0,77 s** · 2,1 s · **89-90 Mo** · 7,4 Mb/s | 0,85-0,86 s · **1,65 s** · 0,32-1,42 s · 2,1-2,3 s · 109-118 Mo · 10,9 Mb/s | — |
| Radeon, Odyssée HDR10 · DV | 0,45 s · 6,8 s · 0,71-1,6 s · 1,3 s · 66 Mo · 12,9 Mb/s ; DV : 0,45 s · 6,9 s · 0,80-1,27 s · 3,0 s · 70 Mo · 7,4 Mb/s | erreur 500 | — |
| Processeur, Parfaits 1080p (son seul) | **0,13 s** · **0,44-0,49 s** · **0,19 s** · 1,8-2,1 s · 13-14 Mo | 0,45-0,69 s · 0,49-0,50 s · 0,21-0,71 s · 1,3-1,8 s · 43-54 Mo | 0,37-0,59 s · 0,82-0,83 s · 0,46-1,01 s · 1,3-1,8 s · 8-14 Mo |

- **L'image démarre plus vite partout** : 2,7 à 3,1 fois plus vite que Jellyfin sur le processeur seul, 1,7 à 2,1 fois sur la RTX, et 1,4 à 1,6 fois plus vite qu'Emby. Les sauts sont deux à cinq fois plus courts sur le processeur seul. Nous y prenons 24 à 28 % de mémoire de moins que Jellyfin, 19 à 27 % de moins qu'Emby.
- **Sur le processeur seul, Jellyfin et Emby ont leurs 30 s plus tôt**, parce qu'ils encodent deux fois moins de débit (4,4 à 5,2 Mb/s, CRF 23) que nous (7,6 à 9,1 Mb/s, CRF 15 plafonné).
- **Parfaits** (image copiée, son converti) : nos 30 s sont maintenant prêtes avant celles de Jellyfin (0,44-0,49 s contre 0,49-0,50 s), avec le nouvel AAC et `-threads:a`. Le premier segment arrive en 0,13 s contre 0,45-0,69 s.
- **Températures** : Tctl monte à 90-91 °C pour les trois serveurs sur le processeur seul, et reste sous 65 °C sur la RTX et sous 48 °C sur la Radeon pour L'Odyssée.

### Les tons dans l'unité de libplacebo (2026-11-30, nuit)

Travail d'un agent, revu et mesuré de nouveau ici. Sur Interstellar à 70 s, notre courbe était derrière celle de Jellyfin face à libplacebo (33,0 dB contre 37,6). **Le pic mesuré n'y est pour rien** : notre filtre trouve 311 nits, libplacebo presque autant, et ni le lissage ni le centile ne changent le résultat. **La cause est l'unité de la courbe** : libplacebo évalue Hable en unités de 203 nits (le blanc de référence de BT.2408), nous en unités de 100 nits, comme `zscale npl=100`. À pic égal, notre image sortait plus claire. Le plancher de 300 nits cachait cet écart dans les scènes dont le pic est plus bas (Forrest).

**La correction :**
- avec `dynamic=1`, la table PQ est mise à l'échelle une fois au démarrage, et le blanc vaut `hable(pic / 203)` : aucune opération de plus par pixel ;
- `min_peak` passe de 300 à 225 nits : à 220, Forrest 110 s et 118 s perdent 0,1 à 0,2 dB ; 225 ne fait perdre aucune scène ;
- le HLG garde son unité de 100 nits, et le pic fixe (sans `dynamic`) ne change pas au bit près.

Elle est dans les trois filtres : processeur, CUDA et Vulkan. Sur la carte, le shader reçoit l'échelle de la PQ par une constante poussée.

16 scènes de 8 s, banc `~/cmp/tons-agent` sur le N100 : libplacebo 7 par Vulkan, Hable, `contrast_recovery=0`, `gamut_mode=clip`, sa propre détection du pic. Chaque case : PSNR Y face à libplacebo (calculé sur l'erreur moyenne des 8 s) · luminance moyenne · pic médian. Les chiffres « après » sont refaits ici avec le FFmpeg de production (`ffmpeg.sh`) et retombent sur ceux de l'agent :

| Scène | Avant | **Après** | Jellyfin `tonemapx` | Luminance de libplacebo |
|---|---|---|---|---|
| Forrest 10 s | 45,03 · 77,4 · 300 | **48,85** · 76,0 · 225 | 35,69 · 72,5 | 76,4 |
| Forrest 30 s | 47,13 · 65,6 · 300 | **49,30** · 64,6 · 225 | 36,71 · 61,7 | 64,9 |
| Forrest 55 s | 43,95 · 91,1 · 300 | **50,95** · 89,6 · 225 | 34,95 · 85,4 | 89,7 |
| Forrest 80 s | 45,64 · 75,5 · 300 | **51,28** · 74,1 · 225 | 35,91 · 70,8 | 74,5 |
| Forrest 110 s (sombre) | 47,35 · 51,8 · 300 | **47,98** · 51,2 · 225 | 38,80 · 49,2 | 51,4 |
| Forrest 118 s (sombre) | 47,07 · 57,7 · 300 | **47,37** · 57,0 · 225 | 37,56 · 54,6 | 57,3 |
| Interstellar 3 s | 38,19 · 70,8 · 300 | **41,73** · 70,1 · 225 | 32,07 · 67,0 | 71,0 |
| Interstellar 15 s | 36,49 · 76,0 · 300 | **49,36** · 73,5 · 274 | 34,35 · 71,9 | 73,6 |
| Interstellar 35 s | 38,93 · 70,4 · 300 | **42,63** · 70,0 · 225 | 33,44 · 66,7 | 69,5 |
| Interstellar 50 s | 39,35 · 70,4 · 300 | **39,93** · 69,8 · 225 | 33,20 · 66,6 | 69,8 |
| **Interstellar 70 s** | 33,01 · 76,1 · 311 | **50,40** · 72,0 · 311 | 37,56 · 72,4 | 72,0 |
| Interstellar 100 s (clair) | 36,30 · 88,2 · 300 | **47,09** · 86,1 · 256 | 32,59 · 83,5 | 86,4 |
| Interstellar 110 s (clair) | 37,37 · 91,1 · 300 | **38,75** · 91,1 · 226 | 31,22 · 86,3 | 90,5 |
| L'Odyssée 20 s (sombre) | 48,60 · 41,0 · 300 | **49,14** · 40,3 · 225 | 40,53 · 38,9 | 40,7 |
| L'Odyssée 60 s | 46,98 · 57,8 · 300 | **50,47** · 56,7 · 225 | 38,45 · 54,3 | 57,0 |
| L'Odyssée 100 s | 44,67 · 81,7 · 300 | **51,54** · 80,2 · 225 | 35,92 · 76,6 | 80,4 |

**Le bilan :**
- aucune scène ne perd : le plus petit gain est de 0,3 dB ;
- nous sommes devant le `tonemapx` de Jellyfin (son filtre processeur) partout, de 6,7 dB (Interstellar 50 s) à 16,0 dB (Forrest 55 s) ;
- la luminance moyenne tombe à 1,1 niveau de celle de libplacebo, au plus.

**Ce qui reste :** Interstellar 50 s et 110 s restent vers 39 dB sur l'erreur moyenne : quelques images y tombent à 31-35 dB (42,5 et 44,5 dB en moyenne des images, plus bas). Probablement parce que libplacebo applique la courbe à la luminance, et nous à la composante la plus forte, et aussi à cause de la gamme de couleurs.

**Le filtre CUDA** (RTX 3050 du portable) suit le filtre processeur à 3 niveaux près sur une rampe de gris, avec `dynamic=1` comme avec un pic fixe. C'était déjà le cas avant la correction.

**Un écart de couleurs qui venait de la mesure, pas des filtres.** Sur des images unies 1080p (codes 10 bits Y/U/V, `peak=1000`), avec `hwdownload,format=nv12,format=yuv420p` après le filtre pour carte :

| Entrée Y/U/V | Processeur | CUDA (RTX) | Vulkan (N100) |
|---|---|---|---|
| 502/512/600 | 95/137/210 | 111/127/208 | 111/127/208 |
| 502/600/512 | 110/190/121 | 114/190/117 | 114/190/117 |
| 502/512/707 (rouge très saturé) | 66/127/238 | 86/114/236 | — |

- Un calcul indépendant en double précision, fait à partir des formules, retombe sur les valeurs du processeur. Sur le gris neutre, les trois concordent à 1 ou 2 près ; l'écart grandit avec la saturation.
- **La cause** (trouvée par un agent) : la NV12 que le filtre Vulkan écrit vaut exactement 95/137/210, comme le processeur, sur Intel comme sur lavapipe. Les filtres pour carte ne déclarent que leur format de pixels (`FILTER_SINGLE_PIXFMT`). Leur lien de sortie garde donc l'espace de couleur de l'entrée (`bt2020nc`), alors que les images sont étiquetées BT.709. La conversion logicielle qui suit (`auto_scale`) passe alors de BT.709 à BT.2020 et fausse les couleurs. Le filtre processeur, lui, déclare BT.709 et la plage limitée.
- **Les images servies n'étaient pas touchées.** Dans le serveur, le filtre pour carte va directement à l'encodeur, sans conversion. La sortie réelle est étiquetée `bt709/bt709/bt709/tv`, sur la RTX (NVENC), sur le N100 (`h264_vaapi`, avec ou sans copie) et sur le processeur. Seuls nos bancs, qui convertissent par logiciel après le filtre (`ev.sh`, `tonecheck.sh`), étaient faussés.
- **Le correctif** : les filtres Vulkan et CUDA déclarent maintenant leur sortie en BT.709 et en plage limitée (`query_formats`), comme le filtre processeur. Avec la même conversion après `hwdownload`, ils rendent alors exactement les valeurs du processeur : sur 7 couleurs unies pour Vulkan (Intel et lavapipe), sur les 3 lignes du tableau et le gris pour CUDA. La durée de la chaîne du serveur ne change pas :
  - N100, Forrest 60 s, `h264_vaapi` basse consommation : 8,58 à 8,69 s avant, 8,58 à 8,61 s après ;
  - RTX, Interstellar 30 s : 2,48 à 2,51 s avant, 2,47 à 2,52 s après.

**Vulkan face à libplacebo, les 16 scènes** (`tonecheck.sh`, PSNR Y). Trois versions du filtre Vulkan sont mesurées :
- avant, avec le défaut des étiquettes ;
- A, le correctif seul : unité de 100 nits, plancher de 300 ;
- B, le correctif avec le changement d'unité, ce qui est livré.

Le filtre processeur est le même dans les trois constructions.

| Scène | Processeur | Vulkan avant | Vulkan A | **Vulkan B** |
|---|---|---|---|---|
| Forrest 10 s | 48,86 | 41,70 | 45,03 | **48,86** |
| Forrest 30 s | 49,46 | 43,57 | 47,31 | **49,47** |
| Forrest 55 s | 51,12 | 43,31 | 43,96 | **51,13** |
| Forrest 80 s | 51,36 | 41,84 | 45,70 | **51,36** |
| Forrest 110 s | 48,00 | 41,49 | 47,38 | **48,00** |
| Forrest 118 s | 47,50 | 40,35 | 47,10 | **47,50** |
| Interstellar 3 s | 42,38 | 38,18 | 39,49 | **42,38** |
| Interstellar 15 s | 49,41 | 41,35 | 36,55 | **49,40** |
| Interstellar 35 s | 43,48 | 41,99 | 40,45 | **43,48** |
| Interstellar 50 s | 42,46 | 39,58 | 39,91 | **42,46** |
| Interstellar 70 s | 50,40 | 43,19 | 33,02 | **50,39** |
| Interstellar 100 s | 47,82 | 37,82 | 37,17 | **47,82** |
| Interstellar 110 s | 44,53 | 37,78 | 38,20 | **44,53** |
| L'Odyssée 20 s | 50,37 | 40,96 | 49,21 | **50,37** |
| L'Odyssée 60 s | 50,54 | 42,98 | 47,00 | **50,54** |
| L'Odyssée 100 s | 51,70 | 43,75 | 44,74 | **51,70** |

Vulkan B rend l'image du processeur à 0,01 dB près sur chaque scène, avec la même luminance moyenne et les mêmes pics. Ce tableau donne la moyenne des PSNR de chaque image, comme FFmpeg l'affiche. Le tableau plus haut donne le PSNR de l'erreur moyenne, plus sévère quand quelques images s'écartent : même construction, mêmes images (les sorties « après » et « processeur » sont identiques, `~/cmp/tons-agent/data/*/ev`), seul le calcul change. L'écart est faible sauf sur Interstellar 50 s (39,93 contre 42,46) et 110 s (38,75 contre 44,53), où certaines images tombent à 31-35 dB. Comptée ainsi, notre avance sur Jellyfin va de 9,1 dB (Interstellar 50 s) à 16,2 dB (Forrest 55 s). Le HLG et le Dolby Vision 5 n'ont été mesurés ni sur Vulkan ni sur CUDA.

**Les 39,6 dB du tableau du 28-11** (Vulkan face au processeur, après encodage) n'ont pas été retrouvés. La même mesure refaite (Forrest 30 s, `h264_vaapi` basse consommation à 12 Mb/s, avec et sans copie) donne 46,80 dB en Y (U 52,55, V 52,25), avant comme après le correctif, au bit près. Ce chiffre est limité par la comparaison de deux encodages matériels, pas par les filtres : avant encodage, Vulkan et processeur sont identiques (ci-dessus).

### Pixel 6 : les tampons du décodeur MFC, et Jellyfin sans son enveloppe (2026-11-30, nuit)

Travail d'un agent, sur le FFmpeg déployé (`/opt/protoflix-test`, 9.1-protoflix). Chaque commande est lancée seule, sur 30 s, en alternance, médiane de 3. Avant chaque passe, l'agent vérifiait que ni Jellyfin, ni une lecture, ni un autre essai ne tournait. Le Pixel est resté chaud pendant la seconde moitié des séries : 70 à 80 °C au départ, à cause d'un autre agent.

**Les tampons de capture du décodeur.** FFmpeg réserve 20 tampons de capture pour `hevc_v4l2m2m`. Chacun garde une image décodée entière : 25 Mo en 4K P010, 12 Mo en 8 bits. Avec la commande du serveur, son compris (durée · processeur · mémoire de pointe) :

| Extrait | 20 tampons (avant) | 10 tampons | 8 tampons |
|---|---|---|---|
| Interstellar 4K HDR10 | 7,79 s · 13,3 s · 662 Mo | 7,67 s · 13,3 s · **424 Mo** | 7,62 s · 13,3 s · 377 Mo |
| Heart 4K SDR | 6,54 s · 8,49 s · 320 Mo | 6,55 s · 8,52 s · **232 Mo** | 6,55 s · 8,51 s · 214 Mo |
| Forrest 4K HDR10 | 5,92 s · 4,16 s · 498 Mo | — | 5,82 s · 3,86 s · 285 Mo |
| L'Odyssée 4K HDR10 | 6,37 s · 5,33 s · 663 Mo | — | 6,35 s · 5,51 s · 376 Mo |
| L'Odyssée 4K DV 8.1 | 7,31 s · 10,7 s · 662 Mo | 7,26 s · 10,7 s · **425 Mo** | 7,20 s · 10,6 s · 377 Mo |

- **La mémoire est vraiment rendue.** Ces tampons ne comptent presque pas dans le cgroup, mais `MemAvailable` baisse d'autant : Interstellar prend 679 Mo à 20 tampons, 414 Mo à 10, 357 Mo à 8. Les températures ne changent pas.
- **Le démarrage gagne 50 à 200 ms.** Mesuré avec le vrai serveur et un client HLS, binaire déployé contre `main` avec 8 tampons, premier segment puis saut :
  - Interstellar : 0,71 → 0,70 s, et 1,11 → 0,89 s ;
  - Heart : 0,65 → 0,55 s, et 0,93 → 0,87 s ;
  - L'Odyssée : 0,76 → 0,61 s, et 1,92 → 1,71 s ;
  - Dolby Vision : 0,77 → 0,56 s, et 1,16 → 1,02 s.

  Le binaire de `main` est plus récent que celui déployé : tout l'écart ne vient pas forcément des tampons.
- **Même image** : les 720 images décodées puis passées au G2D (`framemd5`) sont identiques à 20, 8 et 6 tampons, sur les 5 extraits 4K.
- **Les limites** :
  - à 4 tampons, le HEVC bloque ;
  - à 6, Heart et Forrest ralentissent (6,81 s contre 5,91 s) ;
  - en H.264 (Parfaits 1080p, 5 références), 6 et 8 bloquent dès le départ, alors que 12 et 16 passent ;
  - en 4K HEVC, 8 et 10 passent 50 départs sur 50 chacun, plus 36 lectures dans le serveur.
- **Ce que fait le serveur** (`gs101DecodeBuffers`, `hardware.go`) : **10 tampons**, seulement pour du HEVC au-dessus de 1080p sur le MFC. Les niveaux HEVC limitent une image 4K à 6 références, et nos films en gardent 5. Tout le reste ne change pas : H.264, images plus petites, taille inconnue (un plan enregistré avant ce changement), et les autres machines.

**Jellyfin sans son enveloppe.** Les commandes « avant » de l'enveloppe modifiée de l'utilisateur ont été lancées avec le FFmpeg de Jellyfin, sans la réécriture : décodage, mise à l'échelle et tons sur le processeur (`tonemapx`), encodage au MFC, son en stéréo 256k. L'agent a aussi lancé le réglage par défaut de Jellyfin, sans accélération (libx264 `veryfast`, CRF 23)  ; ses options x264 viennent du souvenir qu'a l'agent du code de Jellyfin, non vérifié. Durée · processeur · mémoire (vitesse) :

| Extrait (30 s) | ProtoFlix | Jellyfin en V4L2 | Jellyfin sans accélération |
|---|---|---|---|
| Interstellar | 7,7 s · 13,5 s · 662 Mo (3,9×) | 40,5 s · 201 s · 721 Mo (0,74×) | 53,2 s · 280 s · 933 Mo (0,56×) |
| Heart | 6,6 s · 8,6 s · 320 Mo (4,5×) | 36,2 s · 230 s · 394 Mo (0,83×) | 45,7 s · 307 s · 549 Mo (0,66×) |
| Forrest | 6,0 s · 4,1 s · 498 Mo (5,0×) | 42,5 s · 204 s · 577 Mo (0,71×) | 52,3 s · 289 s · 733 Mo (0,57×) |
| L'Odyssée HDR10 | 6,5 s · 5,4 s · 663 Mo (4,6×) | 62,5 s · 345 s · 592 Mo (0,48×) | 82,9 s · 564 s · 825 Mo (0,36×) |
| L'Odyssée DV 8.1 | 7,4 s · 10,6 s · 662 Mo (4,1×) | 59,0 s · 313 s · 746 Mo (0,51×) | 79,4 s · 502 s · 975 Mo (0,38×) |
| Parfaits (son seul) | 3,0 s · 3,9 s · 38 Mo (10×) | 1,07 s · 1,9 s · 46 Mo (28×) | idem |

Un Jellyfin normal ne tient le temps réel sur aucune 4K du Pixel : il plafonne entre 0,36× et 0,83×. Il monte à 92-94 °C, et ses petits cœurs sont bridés à 0,30-0,40 GHz. ProtoFlix monte à 81-91 °C. Les colonnes ProtoFlix ont encore les 20 tampons. Sur Parfaits, l'AAC fait presque tout le temps : le démultiplexage et le remux prennent 0,19 s, le décodage AC3 0,04 s de plus. Avec l'AAC en NEON (`/root/pf-chk`), ces 2,97 s tombent à **1,19 s**, pour le même processeur.

**L'AAC NEON dans la construction de production** (`ffmpeg.sh` arm64, `/root/pf-chk`), 30 s de 5.1 à 640 kb/s, médiane de 3 : 1,72 s (1,91 s de processeur) sur un fil, **1,34 s** (3,52 s de processeur) en fils automatiques. Les deux sorties ont le même MD5, à chaque passe.

**Autres pistes, mesurées seulement** :
- **Sur la chaîne MFC**, limiter aux gros cœurs (4-7) garde la durée (7,70 contre 7,72 s) et économise 10 % de processeur. Les petits cœurs seuls sont 2,2 fois plus lents. `-filter_threads 1` n'a pas d'effet.
- **Sur la chaîne logicielle** (Parfaits 1080p vers 720p), limiter aux gros cœurs donne 21,9 s contre 22,3 s, et **35 % de processeur en moins** (81 s contre 125 s). Vérifié depuis : x264 n'y gagne pas (plus lent et plus chaud à plusieurs), voir « Pixel 6 : limiter FFmpeg aux gros cœurs ».
- **Le serveur Go** coûte environ 3 % d'un cœur pendant une lecture, et 54 à 79 Mo. Il ajoute 0,11 à 0,38 s au premier segment par rapport à FFmpeg seul, sans cause trouvée.

**Écartés** :
- `-core_only 1` pour le DTS-HD : il perd la partie sans perte, donc le son change ;
- `-noaccurate_seek` : il déplace le point de départ ;
- moins de fils pour x264 ;
- moins de tampons de sortie au décodeur, ou de capture à l'encodeur : presque rien.

### Pixel 6 : le FFmpeg de la nuit déployé (2026-11-30, 09:23)

`deploy/package/ffmpeg.sh` arm64 depuis main (clé de cache `32317056fc5b39e7`), posé dans `/opt/protoflix-test/ffmpeg` avec le serveur main 15cbe3e1 (10 tampons MFC). L'ancien dossier (9.1 du 2026-11-28) est gardé en `ffmpeg.avant-dep30`. Personne ne regardait. Essais sur le Pixel, ancien et nouveau en alternance, processeur à 43-62 °C :

- **Même image** : décodage de Heart 4K (3 s à 2 min), par le MFC comme par le processeur, `framemd5` identiques entre les deux FFmpeg.
- **Même son, 2,5 fois plus vite** : Parfaits, 30 s de 5.1 en AAC 640 kb/s, même MD5. L'ancien met 2,98 à 3,01 s, le nouveau **1,17 à 1,25 s** (trois passes chacun).
- **La chaîne MFC** avec `-num_capture_buffers 10` (Heart 4K, 10 s, G2D vers 1080p, encodage MFC) passe sous le compte `protoflix-media` en 2,79 s.

### Le portable : pourquoi nos 30 s arrivent après celles de Jellyfin sur la RTX (2026-11-30)

Travail d'un agent. Ryzen 5 5600H, RTX 3050 4 Go (pilote 595.84), Ubuntu live. Notre FFmpeg (`ff-aac2`, 9.1-protoflix). Les deux extraits de L'Odyssée (HEVC 10 bits, 3840×2160, 23,976 im/s), avec la commande relevée dans le serveur de `main` (21:42) :
- HDR10 : 12 Mb/s, donc `p3` ; son AAC copié ;
- Dolby Vision 8.1 : 6,4 Mb/s, donc `p4` ; E-AC-3 converti en AAC 5.1 à 640 kb/s.

FFmpeg est lancé seul, hors du serveur, avec l'extrait en descripteur 3 comme dans le serveur, et sa sortie HLS dans `/tmp`. Le chronomètre s'arrête quand la liste annonce 30 s. Médiane de 3 passes en alternance, le premier passage jeté, 1 s entre deux passes. Avant chaque passe, aucun autre travail sur la carte (`nvidia-smi`, `ps`). Scripts : `/opt/pf/rtx30` sur le portable.

**L'écart vient de la mesure.** Le banc compte les 30 s à partir du premier segment reçu. Le nôtre arrive deux fois plus tôt. Depuis la demande (premier segment + 30 s), avec les chiffres du banc (« Le portable avec L'Odyssée, tous les chemins ») :

| Extrait | ProtoFlix | Jellyfin |
|---|---|---|
| HDR10 | **2,31-2,34 s** | 2,34-2,36 s |
| Dolby Vision 8.1 | **2,45-2,46 s** | 2,50-2,51 s |

Le spectateur a ses 30 s aussi tôt en HDR10, et 2 % plus tôt en Dolby Vision.

**Où passe le temps** (30 s, `-f null`, sans le son, étapes ajoutées une à une) :

| Étape | HDR10 | Dolby Vision |
|---|---|---|
| Décodage NVDEC seul | 2,02 s | 2,09 s |
| + réduction Lanczos | 2,14 s | 2,25 s |
| … bilinéaire au lieu de Lanczos (repère) | 2,03 s | 2,10 s |
| + nos tons, pic de chaque scène | 2,17 s | 2,28 s |
| … pic fixe | 2,17 s | 2,29 s |
| + NVENC (`p3` · `p4`) | 2,32 s | 2,46 s |
| Décodage par le FFmpeg de Jellyfin | 2,03 s | 2,10 s |

- **Le décodage 4K fait 85 à 87 % du temps.** Celui de Jellyfin va à la même vitesse.
- Le Lanczos coûte 0,12 à 0,16 s, et NVENC 0,15 à 0,18 s. Le pic de chaque scène ne coûte rien.
- La carte n'est jamais pleine : NVDEC 63 à 77 %, calcul 52 à 64 %.

**Ce qui ne coûte rien** (commande du serveur, HLS, 30 s annoncées ; HDR10 · Dolby Vision) :

| Essai | Premier segment | 30 s |
|---|---|---|
| Commande du serveur | 0,31 · 0,35 s | 2,17-2,18 · 2,31-2,33 s |
| Sans `-readrate` | 0,31 · 0,35 s | 2,18 · 2,32 s |
| Dolby Vision sans le son | · 0,35 s | · 2,32 s |
| Dolby Vision, fils du son automatiques | · 0,35 s | · 2,32 s (processeur 3,3 s au lieu de 1,9) |
| Confinée par le lanceur, cache CUDA copié | 0,33 · 0,36 s | 2,20 · 2,35 s |
| États de veille du processeur coupés (`/dev/cpu_dma_latency` à 0) | 0,34 · 0,38 s | 2,19 · 2,36 s |

**Le serveur n'ajoute rien.** À travers le vrai serveur, FFmpeg démarre 33 ms après la demande. Le premier segment est écrit à 0,44 · 0,48 s, et le client a ses 30 s à 2,34 · 2,50 s. Ce sont les chiffres de FFmpeg seul quand la carte a reposé 8 s avant, comme dans le banc : premier segment 0,43 · 0,47 s, 30 s à 2,31 · 2,45 s. **Une carte au repos coûte 0,10 à 0,12 s** (5 %) : elle est éveillée, mais ses horloges sont basses. Jellyfin paie la même chose.

**Les fils du décodeur** (médiane de 4, 30 s avec le son ; durée · mémoire de la carte, à 25 Mo près) :

| Extrait | 1 fil (le serveur) | 2 fils | 3 fils |
|---|---|---|---|
| Odyssée HDR10 (`p3`) | 2,20 s · 612 Mo | 2,16 s · 598 Mo | **2,10 s** · 622 Mo |
| Odyssée Dolby Vision (`p4`) | 2,34 s · 666 Mo | 2,34 s · 694 Mo | 2,33 s · 740 Mo |
| Heart 4K SDR | 1,74 s · 367 Mo | 1,75 s · 367 Mo | 1,73 s · 377 Mo |
| Interstellar 4K HDR10 | 2,45 s · 666 Mo | 2,46 s · 718 Mo | 2,46 s · 746 Mo |
| Forrest 4K HDR10 | 1,95 s · 579 Mo | 1,96 s · 619 Mo | 1,97 s · 643 Mo |

Les paquets H.264 sont les mêmes à l'octet avec 1, 2 ou 3 fils (`framemd5` des 720 paquets). Seule L'Odyssée HDR10 gagne (2 à 4,5 %). Partout ailleurs, rien, et jusqu'à 80 Mo de carte en plus. Or la mémoire de la carte fixe le nombre de spectateurs : le serveur garde un fil.

**Essayés et écartés :**
- `-hwaccel_flags +unsafe_output` : 2,12 · 2,28 s (2 à 3 % de moins), mais 862 · 910 Mo de carte, 250 Mo de plus par conversion.
- `scale_cuda` bicubique : 2,07 · 2,20 s (5 à 6 % de moins). Mais il ne prend que 4 points, contre 12 pour le Lanczos, et l'image s'éloigne de la référence. Face à un spline36 du processeur (`zscale`), nos tons après chacun, 10 s à trois endroits : PSNR Y de 50,0 à 55,2 dB contre 55,4 à 58,2 dB en HDR10, et de 50,9 à 53,6 dB contre 54,8 à 56,4 dB en Dolby Vision. SSIM Y : 0,9958 à 0,9975 contre 0,9975 à 0,9986. C'est une perte.

**Retenu : aucun changement.** Nos 30 s ne sont pas plus tardives : le banc les compte à partir de notre premier segment, qui arrive deux fois plus tôt. FFmpeg seul est limité par le décodage 4K. Le Lanczos et NVENC coûtent chacun 5 à 7 %, et ce sont nos choix d'image.

**Les flux CUDA séparés, mesurés (2026-11-30) :** Travail d'un agent. Même portable : Ryzen 5 5600H, RTX 3050 4 Go (pilote 595.84), Ubuntu live. Les deux extraits de L'Odyssée, la commande du serveur (HLS, 30 s annoncées). Médiane de 4 passes en alternance, le premier passage jeté. Avant chaque passe, aucun autre travail sur la carte. Un FFmpeg construit depuis `HEAD` (cc07193c) avec un patch d'essai : chaque variante s'allume par une variable d'environnement. Sans variable, c'est le code de FFmpeg. Scripts : `/opt/pf/cs` sur le portable.

**La piste vient de la lecture, pas de la mesure.** Dans FFmpeg 9.1, `hwcontext_cuda` laisse bien `stream` à NULL. Le décodeur (`nvdec.c`), `scale_cuda`, nos tons et NVENC passent donc tous sur le flux par défaut. Mais NVDEC et NVENC sont des blocs à part : leur travail ne suit pas ce flux. Sur le flux ne passent que la mise à plat de l'image décodée, sa copie, et nos deux noyaux. Ils dépendent l'un de l'autre, image par image.

| Essai (HDR10 `p3` · Dolby Vision `p4`) | Premier segment | 30 s | Mémoire de la carte |
|---|---|---|---|
| Flux par défaut (FFmpeg) | 0,31 · 0,36 s | 2,20 · 2,35 s | 598 · 666 Mo |
| Un flux créé par carte | 0,31 · 0,35 s | 2,20 · 2,35 s | 598 · 666 Mo |
| Un flux créé, non bloquant | 0,31 · 0,35 s | 2,20 · 2,34 s | 622 · 666 Mo |
| Un flux à part pour le décodeur, attendu avant de passer l'image | 0,33 · 0,36 s | **2,52 · 2,39 s** | 598 · 662 Mo |
| … et les filtres qui attendent leur flux (seul montage sûr) | 0,33 · 0,36 s | 2,51 · 2,39 s | 622 · 710 Mo |
| … et le flux non bloquant pour le reste | 0,32 · 0,35 s | 2,52 · 2,39 s | 622 · 710 Mo |

- Les paquets H.264 sont les mêmes à l'octet dans les six cas (`framemd5` des 720 paquets).
- **Un seul flux, bloquant ou non, ne change rien.** Trois conversions à la fois, 60 s chacune : 11,9 · 13,2 s avec le flux par défaut comme avec le flux non bloquant, et la même mémoire (1 800 · 2 000 Mo).
- **Des flux séparés coûtent 14 % en HDR10 et 2 % en Dolby Vision.** Pour séparer les flux, le décodeur doit attendre sa copie avant de passer l'image. Avec un seul flux, cette copie part sans attente et se fait pendant le décodage suivant.
- Rien d'autre à enlever : `scale_cuda` n'attend la carte qu'au changement de taille. Nos tons l'attendent à chaque image pour lire la mesure du pic, mais le pic fixe va aussi vite (plus haut).

**Retenu : aucun changement, pas de patch.** La carte n'est pas pleine parce que le décodage 4K attend le décodeur de NVDEC, pas parce que les flux se suivent.

Note : les images de `HEAD` ne sont plus celles de `ff-aac2` (les tons ont changé à bbdcfd8f et cc07193c). Les chiffres ci-dessus se comparent entre eux, pas à ceux de `ff-aac2`.

**Pourquoi Jellyfin a ses 30 s plus tôt sur Interstellar et Forrest** (commandes relevées dans son journal, `/opt/pf/jf-rtx-*.cmd`, face aux nôtres, `/opt/pf/pf-rtx-*.cmd`) :

| | Jellyfin 12.4 | ProtoFlix |
|---|---|---|
| Réglage NVENC | `p1`, le plus rapide | `p4` |
| Réduction | `scale_cuda` par défaut, bilinéaire | `scale_cuda` Lanczos (0,12 à 0,16 s sur 30 s) |
| Tons | `tonemap_cuda` bt2390, pic fixe à 100 | `tonemap_protoflix_cuda`, pic de chaque scène |
| Débit (Interstellar · Forrest) | 8,8 · 8,4 Mb/s | 5,4 · 3,5 Mb/s |
| Son (Interstellar) | `libfdk_aac` 5.1 | AAC 5.1 à 640 kb/s |

Jellyfin choisit des réglages plus rapides pour l'image : l'encodeur au plus vite, une réduction bilinéaire, des tons fixes. Il envoie en revanche plus de débit. Les tons sont mesurés en partie (section « Les tons dans l'unité de libplacebo ») : notre filtre CUDA suit notre filtre processeur, qui est 6,7 à 16,0 dB plus près de libplacebo que le `tonemapx` de Jellyfin, son filtre processeur. Son `tonemap_cuda` n'a pas été mesuré face à libplacebo. La qualité d'ensemble de ces deux extraits sur la RTX n'est pas mesurée en VMAF (pas de VMAF sur le portable).

### 30 s depuis la demande (premier segment + 30 s), toutes les machines (2026-11-30)

Le banc (`bench/banc_portable.py`) donne deux temps :
- **premier :** de la demande à la fin du premier segment ;
- **t30 (« 30 s prêtes ») :** les 30 premières secondes, comptées **à partir du premier segment reçu**.

Le spectateur, lui, attend la somme. Chaque case ci-dessous est donc **premier + t30, calculé passe par passe**, puis la plage sur les passes (min-max). Ce n'est ni une somme de médianes, ni une somme de plages. Deux passes par case, sauf mention. Les deux temps sont arrondis au centième dans les fichiers : la somme est juste à 0,01 s près.

Les fichiers bruts sont des lignes JSON de `banc_portable.py`, une par extrait. Sur le portable, dans `/opt/pf` ; sur le N100, dans `~/cmp`.

#### Le portable (Ryzen 5 5600H, RTX 3050, Radeon Vega)

**L'Odyssée, tous les chemins** (`/opt/pf/resultats-ody.jsonl`, essais `ody-cpu|rtx|amd-1|2`, section « Le portable avec L'Odyssée, tous les chemins (2026-11-30, nuit) »). Le serveur de `main` de 21:42, Jellyfin 12.4, Emby 4.10 sur le processeur seul.

| Chemin, extrait | ProtoFlix | Jellyfin | Emby |
|---|---|---|---|
| Processeur, Parfaits (son seul) | **0,57-0,62 s** | 0,94-1,19 s | 1,19-1,42 s |
| Processeur, Heart 4K SDR | 10,05 | 8,34-8,66 | **7,55-7,56** |
| Processeur, Interstellar 4K HDR10 | 11,61-11,83 | 11,87-12,06 | **9,57-9,63** |
| Processeur, Forrest 4K HDR10 | 9,59-9,76 | 9,69-10,07 | **7,59-7,65** |
| Processeur, Odyssée HDR10 | 15,26-15,43 | 14,32-14,43 | **11,25-11,43** |
| Processeur, Odyssée DV 8.1 | 14,81-14,87 | 13,95-13,99 | **11,02-11,18** |
| RTX, Parfaits | **0,57-0,58** | 1,05-1,26 | — |
| RTX, Heart | **1,68-1,74** | 1,80-1,85 | — |
| RTX, Interstellar | 2,41-2,42 | **2,19-2,22** | — |
| RTX, Forrest | 1,91-1,96 | **1,73-1,74** | — |
| RTX, Odyssée HDR10 | **2,31-2,34** | 2,34-2,36 | — |
| RTX, Odyssée DV 8.1 | **2,45-2,46** | 2,50-2,51 | — |
| Radeon, Parfaits | **0,57-0,62** | 1,05-1,27 | — |
| Radeon, Heart · Interstellar · Forrest | 5,16-5,27 · 7,44-7,46 · 5,66-5,68 | erreur 500 | — |
| Radeon, Odyssée HDR10 · DV | 7,24-7,25 · 7,39 | erreur 500 | — |

- **Sur le processeur,** nous rattrapons Jellyfin sur Interstellar et Forrest : à égalité ou un peu devant. Il reste devant sur Heart (nous mettons 16 à 20 % de plus) et sur L'Odyssée (6 à 8 % de plus), en encodant deux fois moins de débit (CRF 23, contre CRF 15 plafonné chez nous). Emby a ses 30 s de 17 à 27 % plus tôt que nous sur toutes les 4K : il ne mappe pas les tons HDR et envoie deux fois moins de débit.
- **Sur la RTX,** nous sommes devant sur Heart et L'Odyssée, et derrière sur Interstellar (9 à 10 % de plus) et Forrest (10 à 13 % de plus).
- **Le son seul (Parfaits)** est prêt 1,5 à 2 fois plus tôt que chez Jellyfin, sur les trois chemins.

**Tout ce que coûte une lecture** (`/opt/pf/resultats-tout.jsonl`, essais `tout-*`, section « Tout ce que coûte une lecture, sur le portable (2026-11-29) ») :

| Chemin, extrait | ProtoFlix | Jellyfin | Emby |
|---|---|---|---|
| Processeur, Parfaits | **0,84-0,86 s** | 1,06-1,27 s | 1,19-1,48 s |
| Processeur, Heart | 10,66-10,77 | 8,63-9,08 | **7,59** |
| Processeur, Interstellar | 12,94-13,09 | 12,71-12,82 | **9,64-9,70** |
| Processeur, Forrest | 10,05-10,57 | 10,10-10,16 | **7,73-7,85** |
| RTX, Parfaits · Heart | **0,84-0,85 · 1,72-1,73** | 1,04-1,27 · 1,81-1,85 | — |
| RTX, Interstellar · Forrest | 2,47 · 2,00-2,01 | **2,20-2,22 · 1,73-1,83** | — |
| Radeon, Parfaits | **0,90-0,91** | 1,05-1,27 | — |
| Radeon, Heart · Interstellar · Forrest | 5,20-5,21 · 7,59-7,63 · 5,76-5,81 | erreur 500 | — |

**Le portable sur ses cartes** (`/opt/pf/resultats-cartes.jsonl`, essais `cartes-*`, section « Le portable sur ses cartes, face à Jellyfin (2026-11-29) ») :

| Chemin, extrait | ProtoFlix | Jellyfin |
|---|---|---|
| RTX, Parfaits | **0,85-0,86 s** | 1,05-1,27 s |
| RTX, Heart (carte réveillée pendant la mesure) | 3,31-3,32 | 3,32-3,35 |
| RTX, Interstellar | 2,44 | **2,20-2,22** |
| RTX, Forrest | 2,01 | **1,73** |
| Radeon, Parfaits | **0,85** | 1,05-1,27 |
| Radeon, Heart · Interstellar · Forrest | 5,22 · 7,57-7,60 · 5,74-5,78 | erreur 500 |

Sur Heart, les deux serveurs paient le réveil de la carte : ils sont à égalité.

**La 0.1.0 sur le processeur seul** (`/opt/pf/resultats-010.jsonl`, essais `rel010-cpu-*`, section « Le portable sur le processeur seul : la 0.1.0 face à Jellyfin et Emby (2026-11-29) ») :

| Extrait | ProtoFlix 0.1.0 | Jellyfin | Emby |
|---|---|---|---|
| Parfaits | 1,37 s | **0,95-1,19 s** | 1,19-1,43 s |
| Heart | 11,13-11,21 | 8,16-8,20 | **7,32** |
| Interstellar | 13,27-13,28 | 11,54-11,59 | **9,22-9,28** |
| Forrest | 10,95-11,02 | 9,17-9,41 | **7,16-7,33** |

**ProtoFlix seul, les étapes du 2026-11-29** (même fichier, processeur seul ; aucun autre serveur dans ces essais). De gauche à droite : x264 sur 12 fils (`fils`, tableau « 12 fils ») ; Fraunhofer (`fdk`, colonne « Fraunhofer ») ; AAC accéléré (`aac`, colonne « avant » de « Les deux changements dans le serveur ») ; fils bornés et guet à 5 ms (`tick`, colonne « après » du même tableau) ; départ de l'image clé (`cle`) ; ancienne conversion finie en arrière-plan (`nett`, trois passes) :

| Extrait | `fils` | `fdk` | `aac` | `tick` | `cle` | `nett` |
|---|---|---|---|---|---|---|
| Parfaits | 1,37 s | 0,85-0,87 | 0,85-0,86 | 0,84-0,85 | 0,86-0,91 | 0,85-0,90 |
| Heart | 10,69-10,70 | 10,61-10,76 | 10,83-10,86 | 10,47-10,48 | 10,49-10,65 | 10,41-10,54 |
| Interstellar | 12,39-12,52 | 12,13-12,37 | 12,65-13,04 | 12,22-12,28 | 12,21-12,46 | 12,19-12,49 |
| Forrest | 10,15-10,21 | 10,00-10,15 | 10,32-10,35 | 9,96-9,97 | 9,70-9,96 | 9,85-9,90 |

**Un passage seulement** (`/opt/pf/resultats-memoire.jsonl`, section « Tout ce que coûte une lecture », relevés de la mémoire des programmes et de `-threads 1`) :

| Extrait | Processeur : PF · JF | RTX : PF · JF | RTX, `-threads 1` (PF) | Radeon, `-threads 1` (PF) |
|---|---|---|---|---|
| Parfaits | **0,90** · 1,27 s | **0,84** · 1,27 s | 0,84 s | 0,85 s |
| Heart | 10,64 · **8,97** | **1,72** · 1,74 | 1,68 | 5,26 |
| Interstellar | **12,94** · 13,28 | 2,48 · **2,22** | 2,42 | 7,48 |
| Forrest | **10,20** · 10,82 | 1,97 · **1,73** | 1,96 | 5,65 |

#### Le N100 d'un collègue (Intel, 4 cœurs)

**L'Odyssée, HDR10 et Dolby Vision** (`~/cmp/resultats-odyssee.jsonl`, section « N100 : L'Odyssée en IMAX, HDR10 et Dolby Vision (2026-11-30, nuit) »). ProtoFlix de `main` (21:42), Jellyfin 12.4 en QSV. ProtoFlix a quatre passes sur les extraits communs (essais `odyssee-*` et `odyssee-dv-*`), deux sur le Dolby Vision :

| Extrait | ProtoFlix | Jellyfin QSV |
|---|---|---|
| Parfaits (son seul) | **1,16-1,17 s** | 1,45-1,80 s |
| Heart 4K SDR | **3,75-3,78** | 4,23-4,27 |
| Interstellar 4K HDR10 | **5,52-5,67** | 6,38-6,43 |
| Forrest 4K HDR10 | **4,06-4,10** | 4,80-4,84 |
| Odyssée HDR10 IMAX | **5,17-5,24** | 5,80-5,84 |
| Odyssée DV 8.1 | **5,41** | 6,24-6,26 |

**Sur le N100, ProtoFlix a ses 30 s plus tôt partout :** de 10 à 15 % sur les 4K, et 20 à 35 % sur le son seul.

**Le serveur de `main` 0597ada4** (`~/cmp/resultats-tout.jsonl`, essais `tout-*`, ProtoFlix seul ; sections « Le N100 avec le serveur de `main` (0597ada4 …) » et la colonne « maintenant » de « Six patchs de plus »). Jellyfin vient du fichier du disque, mesuré le même jour, comme dans le README :

| Extrait | ProtoFlix | Jellyfin QSV (`resultats-disque.jsonl`) |
|---|---|---|
| Parfaits | **1,15-1,17 s** | 1,45-1,87 s |
| Heart | **3,74-3,77** | 4,21-4,30 |
| Interstellar | **5,52-5,55** | 6,37-6,38 |
| Forrest | **4,07** | 4,78-4,81 |

**Le disque relevé** (`~/cmp/resultats-disque.jsonl`, essais `disque-*`, section « Le disque aussi, sans root ») :

| Extrait | ProtoFlix | Jellyfin QSV |
|---|---|---|
| Parfaits | 1,75-1,77 s | 1,45-1,87 s |
| Heart | **3,76-3,80** | 4,21-4,30 |
| Interstellar | **5,51-5,54** | 6,37-6,38 |
| Forrest | 4,83 | **4,78-4,81** |

**Le confinement qui perdait QSV** (`~/cmp/resultats-main.jsonl`, section « N100 : le confinement des moteurs perdait QSV (2026-11-29) ») : `main-*` avant la correction, `env-*` après, `qsv-main-*` pour Jellyfin :

| Extrait | ProtoFlix avant | ProtoFlix corrigé | Jellyfin QSV |
|---|---|---|---|
| Parfaits | 1,76 s | 1,76 s | 1,44-1,87 s |
| Heart | 4,13-4,15 | **3,78-3,81** | 4,23-4,41 |
| Interstellar | 5,93-5,94 | **5,54** | 6,38-6,62 |
| Forrest | 4,71-4,76 | 4,76-4,77 | 4,79-4,80 |

**Les extraits corrigés** (`~/cmp/resultats2.jsonl`, section « N100, extraits corrigés : face à Jellyfin et Emby (2026-11-28, nuit) ») : ProtoFlix `direct-*`, Jellyfin `qsv-*` et `cpu-*`, Emby `cpu-*` :

| Extrait | ProtoFlix (carte) | Jellyfin QSV | Jellyfin processeur | Emby processeur |
|---|---|---|---|---|
| Parfaits | 1,95-1,96 s | 1,44-1,81 s | **1,44 s** | 1,76-2,12 s |
| Heart | **4,12-4,17** | 4,22-4,28 | 20,18-20,34 | 18,18-18,64 |
| Interstellar | **6,11-6,12** | 6,34 | 22,11-22,17 | 15,48-15,50 |
| Forrest | **4,67-4,68** | 4,79-4,82 | 18,29-18,31 | 12,93-13,02 |

#### Sans données par passe

- **Pixel 6 :** aucun passage de `banc_portable.py`. Les mesures du Pixel sont des durées de FFmpeg seul et des premiers segments du serveur, sans t30.
- **OVH (2026-11-09) :** le tableau « De bout en bout » donne déjà un total depuis la demande. Ses fichiers bruts ne sont pas sur les machines relues ici.
- **La 0.1.0 sur le N100** (un passage, section « N100 : QSV dans notre FFmpeg ») : son fichier n'a pas été retrouvé.
- **Écartés :** les fichiers du 2026-11-28 avec les extraits faussés (portable `/opt/pf/resultats.jsonl` et `resultats-docker.jsonl`, N100 `~/cmp/resultats.jsonl`), voir l'avertissement plus haut. Et `/opt/pf/resultats-tout2.jsonl` (essais `tout2` et `tout2b`, 2026-11-29 au soir) : ProtoFlix y répond 503 au premier lancement, et aucun tableau du README n'en vient.

### N100 : ce que le serveur Go ajoute au premier segment (2026-11-30)

Sur le Pixel 6, le serveur ajoutait 0,11 à 0,38 s au premier segment par rapport à FFmpeg seul, sans cause trouvée. Mesuré ici sur le N100 du collègue : serveur de `main` avec des horodatages provisoires (non gardés), sur le port 8099 avec sa propre copie des données, notre FFmpeg `ff-vkunit`, fichier en cache. Le client demande la lecture, puis la playlist, l'init et le premier segment, comme un lecteur HLS. Trois sauts par lecture (30, 50 et 70 %). Machine au repos avant chaque série.

**Où passe le temps d'un départ** (Heart 4K vers 1080p sur la carte, sous `strace -f`, un passage) :

| Étape | Durée |
|---|---|
| HTTP, plan, session écrite dans la base | 8 ms |
| `ffmpeg -version`, à la première lecture seulement | 11-13 ms |
| `fork` + `exec` du lanceur | 2 ms |
| Le lanceur `protoflix module-exec`, jusqu'à l'`exec` de FFmpeg | 23-33 ms |
| FFmpeg, jusqu'à `init.mp4` | 130 ms |
| FFmpeg, jusqu'au premier segment | 155 ms |
| Le serveur voit le segment (regard toutes les 5 ms) | 0,6-5 ms |
| Réponse, puis playlist, init et segment | 3 + 15 ms |

Pendant un saut sur la carte, s'y ajoutent 8 à 17 ms d'attente de la fin de l'ancienne conversion (ses sessions d'encodage sont comptées). Quand la vidéo est copiée, la sonde `firstFrame` prend 70 à 86 ms.

**Première cause : le lanceur.** Chaque FFmpeg et chaque ffprobe passe par `protoflix module-exec`, c'est-à-dire tout le serveur. Go initialise ses 266 paquets avant `main` : 16 ms d'horloge (httpapi 3,4 ms, errorreport 3,3, surfaces 1,5, federation 1,2…). L'ancienne mesure du saut ne voyait que `cmd.Start` (moins de 1 ms) : ce temps se passe dans l'enfant. 40 lancements alternés, médianes :

| Commande | Durée |
|---|---|
| `ffmpeg -version` seul | 5,6 ms |
| par `protoflix module-exec` | 25,4 ms |
| par un lanceur réduit au confinement (3,6 Mo) | 7,1 ms |

Le confinement lui-même (Landlock, seccomp) coûte 1,5 ms. Le reste, 18 ms, c'est le démarrage du gros binaire.

**Deuxième cause : le cache des shaders de Mesa.** Un moteur confiné a pour `$HOME` le dossier de sa conversion, neuf à chaque fois. Les pilotes Vulkan de Mesa (ANV sur Intel, RADV sur AMD) y cherchent leur cache, le trouvent vide, et recompilent nos shaders de tons à chaque départ et à chaque saut. Interstellar (4K HDR10 vers 1080p, tons en Vulkan, QSV), la commande du serveur seule, médiane de 5 :

| `$HOME` de FFmpeg | Premier segment |
|---|---|
| le compte, cache rempli | 368 ms |
| dossier neuf (comme dans le serveur) | 424 ms |
| dossier neuf, cache rempli par une image de synthèse copié dedans (copie comprise) | 370 ms |

Le cache rempli avec un pic de 1000 nits sert aussi à un film à 1242 nits (369,9 ms). **Même image** : les 144 images décodées (`framemd5`) de 6 s de départ et de saut sont identiques avec et sans cache, sur Interstellar et L'Odyssée Dolby Vision, deux passes chacun.

**Retenu dans le serveur** :
- `protoflix-engine` (`cmd/protoflix-engine`) : `module-exec` et `media-run` dans un petit programme, installé à côté de `protoflix`. Le serveur ne s'en sert que s'il est à côté de lui et de la même version (`protoflix-engine version`) ; sinon, il se lance lui-même, comme avant.
- Le cache de Mesa : la détection fait déjà tourner les chaînes Vulkan de la lecture, confinées, sur des images faites par la carte. Le cache qu'elles laissent est gardé. Chaque conversion qui passe par Vulkan en reçoit une copie dans son dossier, comme pour CUDA. Ce qu'un fichier hostile fait écrire là ne sert à aucune autre conversion. Le cache fait 2,2 Mo.
- La version de FFmpeg est demandée pendant l'autotest, plus à la première lecture.

**Résultat dans le serveur**, `main` contre la modification, trois tours alternés de trois lectures, médianes (départ : 9, sauts : 27) :

| Extrait | Départ | Sauts |
|---|---|---|
| Heart, 4K SDR | 266 → **252 ms** | 297 → **272 ms** |
| Parfaits, 1080p, vidéo copiée | 201 → **181 ms** | 268 → **233 ms** |
| Interstellar, 4K HDR10 | 474 → **417 ms** | 641 → **573 ms** |
| L'Odyssée, Dolby Vision 8.1 | 473 → **412 ms** | 669 → **600 ms** |

Soit 14 à 69 ms de moins, sans changer l'image. Sur Parfaits, la sonde `firstFrame` passe aussi par le lanceur : 86 → 71 ms.

**Ce qui reste entre le serveur et FFmpeg seul** (mêmes commandes, sans confinement) : 42 ms sur Heart (252 contre 210 ms), 48 ms sur Interstellar (417 contre 369), 18 ms sur Parfaits (181 contre 163). Il se décompose ainsi :
- avant FFmpeg : 3 à 7 ms (HTTP, plan, base, copie du cache) ;
- le lanceur : 1,5 ms ;
- voir le segment : 0 à 5 ms ;
- la réponse : 2 à 3 ms ;
- la playlist, l'init et le segment : 5 à 10 ms, que tout lecteur HLS demande.

Il reste environ 20 à 25 ms non expliqués, entre le lancement et le segment, pour les conversions sur la carte. Ce n'est ni le confinement (même durée, seul et confiné), ni le disque (dossier sur le disque ou en mémoire : 210-212 ms).

**Pour le Pixel 6** (non mesuré ici) : le lanceur y démarre sur des cœurs ARM, sans doute bien plus lentement. Si les moteurs y passent par le service média, chaque lancement fait même démarrer le gros binaire deux fois (`media-run`, puis `module-exec`). `protoflix-engine` remplace les deux. C'est la piste la plus probable pour les 0,11 à 0,38 s.

**Livré** : `deploy/package/build.sh` construit `protoflix-engine` avec les mêmes réglages que `protoflix` et le pose à côté, dans le paquet Debian et dans l'archive (`install.sh` l'installe). L'image Docker aussi. Reste la mise à jour automatique : elle ne remplace que `protoflix`, et l'ancien lanceur, d'une autre version, est alors ignoré.

### Pixel 6 : le petit lanceur des moteurs mesuré (2026-11-30, 10:24)

Serveur et lanceur de main baaefd08, déployés sur `protoflix-test`. Le Pixel n'a pas Landlock : chaque moteur passe par le service média (`media-run` côté serveur, puis `module-exec` dans le service). Personne ne regardait.

- **Démarrer le binaire seul** (`version`, 3 séries de 10) : 54 à 60 ms pour `protoflix`, 5 à 7 ms pour `protoflix-engine`.
- **Un moteur lancé par le vrai service média** (`ffmpeg -version` sous le compte du serveur, 3 séries de 10 en alternance, `sudo` compris, 50 à 70 ms) :

| Chemin | Par lancement |
|---|---|
| FFmpeg seul | 243 ms |
| Par le service, avec `protoflix` (avant) | 555 à 600 ms |
| Par le service, avec `protoflix-engine` | **295 à 311 ms** |

Le passage par le service coûtait 310 à 360 ms de plus que FFmpeg seul. Il n'en coûte plus que 50 à 70 ms : **environ 0,27 s de moins à chaque lancement d'un moteur**, donc à chaque départ et à chaque saut. C'est l'essentiel des 0,11 à 0,38 s que le serveur ajoutait au premier segment. Pas encore mesuré avec un vrai lecteur : il faudrait un jeton d'administrateur sur le Pixel.

**Incident du déploiement** : main b5597720 a refusé toute vidéo de 10:16 à 10:18. Le service média venait d'être rendu non « dumpable » (audit V1, zone 6), et il ne pouvait plus lancer les moteurs : `fork/exec …: permission denied`. Reproduit à la main hors de systemd, puis corrigé dans 057789ef (l'appel retiré du service, gardé dans le serveur). Seul le Pixel le voyait, puisque seules les machines sans Landlock passent par le service.

### N100 : banc complet avec le petit lanceur (2026-11-30, 10:34)

Serveur de main aff76d24, avec `protoflix-engine` à côté et le FFmpeg amd64 de main (`~/cmp/main2`, `~/cmp/ff-main`). Jellyfin 12.4 en QSV, comme dans les bancs précédents. `run_complet.sh` : `banc_portable.py`, 3 passes par serveur, les 6 extraits, ProtoFlix puis Jellyfin, machine au repos avant. Résultats bruts : `~/cmp/resultats-complet.jsonl` (essais `complet-*` et `qsv-complet-*`). Chaque case donne la plage sur les 3 passes. « Depuis la demande » est premier + t30, passe par passe.

| Extrait | Premier segment | 30 s depuis la demande | Saut (médiane) | Processeur pendant t30 | Mémoire des programmes |
|---|---|---|---|---|---|
| Heart 4K SDR | **0,26-0,29** · 1,00-1,05 s | **3,72-3,74** · 4,19-4,23 s | **0,27-0,28** · 2,94-2,95 s | **4,5-4,7** · 4,7-5,2 s | **67-69** · 156-157 Mo |
| Interstellar 4K HDR10 | **0,41-0,45** · 1,50-1,52 | **5,43-5,46** · 6,35-6,43 | **0,57** · 4,26-4,28 | **6,9-7,1** · 8,0-8,7 | **105-109** · 270-271 |
| Forrest 4K HDR10 | **0,39-0,40** · 1,20-1,30 | **4,01-4,02** · 4,79-4,83 | **0,52-0,53** · 3,56-3,57 | **3,8** · 4,6-4,9 | **89-92** · 250-253 |
| L'Odyssée HDR10 IMAX | **0,41-0,44** · 1,40-1,41 | **5,14-5,20** · 5,80-5,92 | **0,92-0,95** · 3,87-3,97 | **4,3-4,4** · 4,9-5,0 | **102-107** · 213-217 |
| L'Odyssée DV 8.1 IMAX | **0,43-0,44** · 1,50-1,51 | **5,32-5,34** · 6,22-6,27 | **0,60-0,61** · 4,25 | **6,2-6,5** · 7,4-7,5 | **107-109** · 265-270 |
| Parfaits 1080p (son seul) | **0,20** · 0,69-1,70 | **1,13-1,14** · 1,44-2,55 | **0,23-0,24** · 0,82-0,83 | 2,5-2,6 · **1,0-1,6** | **13-15** · 14-32 |

(ProtoFlix · Jellyfin QSV.)

- **Devant partout depuis la demande** : 10 à 17 % plus tôt sur les 4K, et 21 à 55 % sur le son seul.
- **Le premier segment arrive 3 à 4 fois plus tôt**, et les sauts sont 4 à 11 fois plus courts en 4K (3,5 fois sur Parfaits).
- **Moins de processeur** sur toutes les vidéos, et **2,0 à 2,8 fois moins de mémoire en 4K**. Sur Parfaits, Jellyfin prend moins de processeur. Les deux encodent le son en AAC 5.1 à 640 kb/s (son journal : `libfdk_aac -ac 6 -ab 640000`), mais `libfdk_aac` coûte moins que notre AAC à tous ses fils : 1,14 s contre 3,08 s de processeur pour 30 s de Heart (plus haut).
- **Températures** : le boîtier monte à 46-60 °C chez nous, 50-59 °C chez Jellyfin.
- **Face au serveur d'hier soir** (`odyssee-dv`, main de 21:42, mêmes extraits) : le premier segment baisse de 0,46-0,52 à 0,39-0,45 s sur les 4K HDR, et de 0,22-0,24 à 0,20 s sur Parfaits. Les sauts baissent de 0,58-0,68 à 0,52-0,61 s, et de 1,00 à 0,93 s sur L'Odyssée HDR10. Les 30 s depuis la demande gagnent 0,03 à 0,09 s. C'est le petit lanceur et le cache Mesa gardé.

### N100 : l'image d'Emby, à côté de ProtoFlix et de Jellyfin (2026-11-30)

Travail d'un agent sur le N100 d'un collègue, banc `bench/embyq.py`. Emby 4.10.2 sans abonnement, donc sur le processeur seul.

**Les commandes d'Emby viennent de son propre journal** (`emby-data/logs/ffmpeg-transcode-*`), après une vraie lecture des six extraits par `banc_portable.py` (essai `embyq-1`). Sur les films HDR, le journal dit : « Tone Mapping would be desired, but software tone mapping is disabled ». C'est son réglage par défaut. Emby réduit l'image (`scale=width=1920:height=…,format=yuv420p`) : les codes PQ 10 bits sont coupés en 8 bits, sans courbe de tons. Le flux reste étiqueté BT.2020 et PQ. Son x264 : `veryfast`, profil `main`, CRF 23, `subme=0:me_range=4:rc_lookahead=10:partitions=none`, une image clé toutes les 72 images. Son plafond, toujours tiré du journal : 11,36 Mb/s pour Heart, 5,25 pour Forrest, 8,14 pour Interstellar, 11,68 pour L'Odyssée HDR10, 9,58 pour L'Odyssée DV. Le son : AAC 5.1 à 384 kb/s, ou copié s'il est déjà en AAC. Le Dolby Vision 8.1 est traité comme du HDR10 (couche de base).

Jellyfin 12.4 a été passé sur le processeur le temps d'une lecture (`mb_mode.py jellyfin none`), puis remis en QSV ; ses réglages sont revenus à l'identique. Ses commandes viennent aussi de son journal : `tonemapx` (bt2390, pic 100), `veryfast`, CRF 23, `subme=0:me_range=16:rc_lookahead=10:me=hex`. L'Odyssée DV passe chez lui par le même `tonemapx` que le HDR10.

**Les tons face à libplacebo.** Les 16 scènes de 8 s de `~/cmp/tons-agent`, mêmes conditions que la section « Les tons dans l'unité de libplacebo » : l'image d'Emby avant encodage (`em.nut`, son propre FFmpeg 5.1), jugée par `ev.sh` comme une image SDR, en PSNR Y (erreur moyenne) face à libplacebo. ProtoFlix et Jellyfin sont repris de cette section (colonne « Après » et `tonemapx`). PSNR Y · luminance moyenne :

| Scène | ProtoFlix | Jellyfin | Emby | Luminance de libplacebo |
|---|---|---|---|---|
| Forrest 10 s | **48,85** · 76,0 | 35,69 · 72,5 | 30,37 · 74,8 | 76,4 |
| Forrest 30 s | **49,30** · 64,6 | 36,71 · 61,7 | 28,18 · 64,3 | 64,9 |
| Forrest 55 s | **50,95** · 89,6 | 34,95 · 85,4 | 27,52 · 83,2 | 89,7 |
| Forrest 80 s | **51,28** · 74,1 | 35,91 · 70,8 | 29,58 · 71,6 | 74,5 |
| Forrest 110 s (sombre) | **47,98** · 51,2 | 38,80 · 49,2 | 28,89 · 51,7 | 51,4 |
| Forrest 118 s (sombre) | **47,37** · 57,0 | 37,56 · 54,6 | 27,90 · 57,0 | 57,3 |
| Interstellar 3 s | **41,73** · 70,1 | 32,07 · 67,0 | 22,10 · 63,2 | 71,0 |
| Interstellar 15 s | **49,36** · 73,5 | 34,35 · 71,9 | 19,95 · 64,2 | 73,6 |
| Interstellar 35 s | **42,63** · 70,0 | 33,44 · 66,7 | 21,95 · 62,5 | 69,5 |
| Interstellar 50 s | **39,93** · 69,8 | 33,20 · 66,6 | 21,15 · 61,8 | 69,8 |
| Interstellar 70 s | **50,40** · 72,0 | 37,56 · 72,4 | 20,54 · 64,4 | 72,0 |
| Interstellar 100 s (clair) | **47,09** · 86,1 | 32,59 · 83,5 | 19,47 · 73,3 | 86,4 |
| Interstellar 110 s (clair) | **38,75** · 91,1 | 31,22 · 86,3 | 18,99 · 75,2 | 90,5 |
| L'Odyssée 20 s (sombre) | **49,14** · 40,3 | 40,53 · 38,9 | 32,65 · 44,5 | 40,7 |
| L'Odyssée 60 s | **50,47** · 56,7 | 38,45 · 54,3 | 30,35 · 59,4 | 57,0 |
| L'Odyssée 100 s | **51,54** · 80,2 | 35,92 · 76,6 | 28,00 · 77,5 | 80,4 |

- **Emby est le plus loin de libplacebo sur toutes les scènes** : 19,0 à 32,7 dB. Nous sommes devant lui de 16,5 dB (L'Odyssée 20 s) à 29,9 dB (Interstellar 70 s). Jellyfin est devant lui de 5,3 à 17,0 dB.
- **Sa luminance moyenne reste proche sur Forrest et L'Odyssée** (à 6,5 niveaux au plus), mais elle tombe de 7 à 15 niveaux sur Interstellar. L'écart de PSNR vient surtout des contrastes et des couleurs : une image PQ lue comme du SDR est terne et délavée.
- **Limite :** c'est l'image qu'Emby envoie, jugée comme SDR. Un client qui lit les étiquettes BT.2020 et PQ du flux peut appliquer lui-même une courbe de tons (certains navigateurs le font). Ce cas n'est pas mesuré ici.

**L'encodage, scène par scène.** Même mesure que l'étape A et que `bench/jfq.py` : chaque serveur est noté contre sa propre image juste avant l'encodage (FFV1 sans perte), quelle que soit sa courbe. 10 s par scène, à 10, 50 et 90 s de chaque extrait. Chaque serveur prend son propre FFmpeg et ses arguments ; seule la sortie HLS est remplacée par un fichier. ProtoFlix : la chaîne processeur du serveur (`zscale` bicubique, `tonemap_protoflix=peak=…:dynamic=1` avec le pic que le serveur lit, CRF 15, `subme=3:trellis=1:me=dia`, 4 fils), sous son plafond réel : 8 Mb/s, ou le débit de la source s'il est plus bas (3,50 Mb/s pour Forrest, 5,43 pour Interstellar, 6,39 pour L'Odyssée DV). Le N100 n'a pas de libvmaf. Les images et les encodages ont donc été faits sur le N100, et la note calculée sur le PC de développement (FFmpeg 9.0.2 de Gyan, `vmaf_v0.6.1`, 4 fils). Seule la luminance de l'image de référence a été transférée : `vmaf_v0.6.1` ne lit pas la chrominance, et sur heart-10 la note est la même avec l'image complète (88,116). Débit fait (kb/s, vidéo seule) · VMAF moyen / 5 % pires :

| Scène | ProtoFlix | Jellyfin | Emby |
|---|---|---|---|
| heart-10 | 8 390 · **95,54 / 93,96** | 1 882 · 88,76 / 85,50 | 1 868 · 88,12 / 84,05 |
| heart-50 | 8 647 · **96,95** / 85,70 | 6 099 · 92,55 / **85,85** | 6 264 · 91,00 / 84,92 |
| heart-90 | 8 349 · **98,90 / 94,47** | 2 461 · 90,74 / 83,81 | 2 562 · 89,54 / 81,35 |
| forrest-10 | 3 766 · **96,79 / 93,85** | 1 669 · 89,95 / 86,43 | 1 400 · 88,26 / 85,08 |
| forrest-50 | 3 778 · **98,14 / 93,71** | 1 661 · 91,73 / 84,30 | 1 292 · 88,58 / 82,13 |
| forrest-90 | 3 740 · **96,70 / 93,53** | 1 466 · 89,91 / 85,76 | 1 277 · 88,04 / 83,92 |
| inter-10 | 5 846 · **99,47 / 97,08** | 2 524 · 94,76 / 90,56 | 1 921 · 92,17 / 88,35 |
| inter-50 | 4 421 · **96,57 / 95,53** | 958 · 92,04 / 89,80 | 744 · 91,39 / 89,00 |
| inter-90 | 5 755 · **97,78 / 95,84** | 1 588 · 92,66 / 89,35 | 1 195 · 91,30 / 88,32 |
| L'Odyssée HDR10, 10 s | 8 632 · **97,35 / 91,79** | 3 827 · 89,91 / 82,23 | 3 324 · 84,15 / 74,71 |
| L'Odyssée HDR10, 50 s | 8 596 · **97,30 / 93,54** | 3 563 · 87,65 / 82,90 | 3 170 · 84,78 / 79,37 |
| L'Odyssée HDR10, 90 s | 8 586 · **96,45 / 93,64** | 1 993 · 88,03 / 84,11 | 1 589 · 85,26 / 81,16 |
| L'Odyssée DV, 10 s | 6 883 · **94,09 / 87,10** | 4 000 · 88,29 / 82,46 | 3 690 · 82,71 / 75,50 |
| L'Odyssée DV, 50 s | 6 865 · **96,18 / 92,01** | 3 178 · 87,35 / 82,20 | 2 874 · 84,60 / 79,06 |
| L'Odyssée DV, 90 s | 6 504 · **95,52 / 93,08** | 1 471 · 88,16 / 84,12 | 1 142 · 86,43 / 81,01 |

- **Emby est derrière Jellyfin sur toutes les scènes** : 0,6 à 5,8 points en moyenne, et 0,8 à 7,5 sur les pires images. L'écart est le plus grand sur L'Odyssée (pires images à 74,7 et 75,5 contre 82,2 et 82,5). Il encode avec moins de débit que Jellyfin, sauf sur heart-50 et heart-90. Ses réglages x264 sont plus rapides : `me_range=4` et `partitions=none`.
- **ProtoFlix est devant les deux sur chaque scène en moyenne** (+4,4 à +9,7 points sur Jellyfin, +5,2 à +13,2 sur Emby), avec 1,4 à 4,6 fois le débit de Jellyfin. Sur les pires images, une exception : heart-50, où nous sommes à 85,70 contre 85,85 pour Jellyfin (et 84,92 pour Emby). Sur le portable, avec 12 fils pour x264, nous étions à 86,29 sur cette scène ; ici x264 a 4 fils.
- **Jellyfin retombe sur les chiffres du portable** (heart-10 : 88,76 / 85,50 contre 88,77 / 85,48 ; inter-50 : 92,04 / 89,80 contre 92,03 / 89,81). La mesure est donc la même d'une machine à l'autre.
- **Interstellar part ici à 5,43 Mb/s**, le débit de sa source, comme dans le serveur ; le banc du portable (`cpu_vmaf.py`) le plafonnait à 3,5 Mb/s.
- **Limite :** l'image d'Emby avant encodage est une image PQ coupée en 8 bits. VMAF n'est pas fait pour juger cette image-là ; ses chiffres d'encodage comparent les encodeurs, pas ce que voit le spectateur (voir les tons plus haut).

Sources : `~/cmp/emby-data/logs/ffmpeg-transcode-*` (30-11, 10:39 à 10:43) et `~/cmp/jf-data/log/FFmpeg.Transcode-2026-11-30_1*` sur le N100 ; tons : `~/cmp/tons-agent/data/*/ev/emby.*` (`python3 table.py apres jellyfin emby`) ; encodage : `bench/embyq.py prep` sur le N100, `bench/embyq.py score` sur le PC.

### Les tons sur le processeur face à Jellyfin, avec le pic de chaque scène (2026-11-30)

Le site disait : sur le processeur seul, ProtoFlix convertit le HDR 1,6 à 1,9 fois plus lentement que Jellyfin. Ce chiffre vient du Xeon d'OVH, avant la 0.1.0 : le FFmpeg de Debian, et nos tons lus dans une table par `lut3d`. Notre filtre `tonemap_protoflix` l'a remplacé depuis. Mais le pic mesuré à chaque image (`dynamic=1`, le réglage du serveur) n'avait jamais été chronométré face à `tonemapx`. C'est fait ici.

**Conditions.** Portable Ryzen 5 5600H (6 cœurs, 12 fils, AVX2), Ubuntu en session live, au calme. Notre FFmpeg de production (`ffmpeg.sh`, commit `8f01e812`). Celui de Jellyfin : `jellyfin-ffmpeg` 8.1.3. Passes alternées, la première jetée (à froid), médiane de 7 pour le filtre seul, de 5 pour la chaîne. Banc : `cputons.py`.

**Le filtre seul.** 120 images 1080p HDR10, déjà réduites, gardées brutes en mémoire. Le temps de simple lecture est retiré. Chaque serveur réduit avant les tons : le filtre reçoit donc du 1080p dans les deux cas. Nous : `tonemap_protoflix=peak=…:dynamic=1`, comme le serveur. Jellyfin : `tonemapx=tonemap=bt2390:desat=0:peak=100`, comme dans son journal. Le serveur donne 2 fils aux filtres (`-filter_threads 2`).

| Extrait | Fils | **ProtoFlix** | Pic fixe | `tonemapx` | Écart |
|---|---|---|---|---|---|
| Interstellar 1920×1080 | 1 | **971 ms** | 910 | 1303 | −25 % |
| | 2 | **414 ms** | 371 | 561 | −26 % |
| | 6 | **145 ms** | 135 | 225 | −36 % |
| | 12 | **159 ms** | 147 | 206 | −23 % |
| Forrest 1920×802 | 1 | **720 ms** | 686 | 970 | −26 % |
| | 2 | **324 ms** | 279 | 423 | −23 % |
| | 6 | **109 ms** | 95 | 175 | −38 % |
| | 12 | **116 ms** | 112 | 172 | −33 % |
| L'Odyssée 1920×1080 | 1 | **962 ms** | 921 | 1277 | −25 % |
| | 2 | **423 ms** | 374 | 544 | −22 % |
| | 6 | **151 ms** | 127 | 237 | −36 % |
| | 12 | **157 ms** | 147 | 203 | −23 % |

- **Nous sommes devant partout**, de 22 à 38 %, pic mesuré compris.
- **La mesure du pic coûte** 4 à 7 % du filtre sur un fil, 12 à 16 % sur deux, soit 0,3 à 0,4 ms par image.
- Sur 12 fils, notre filtre va un peu moins vite que sur 6 (les cœurs logiques). Le serveur n'en donne que 2.

**La chaîne entière, sans encodage.** 30 s de chaque film 4K : décodage, réduction et tons, sortie `-f null`. L'encodeur est retiré, pour que la différence de débit (CRF 15 chez nous, CRF 23 chez Jellyfin) ne cache rien. Chaque serveur avec sa propre commande. Nous : `-threads 6 -filter_threads 2`, `zscale` bicubique, nos tons. Jellyfin : ses options, `scale`, `tonemapx`, ses fils par défaut. Durée · processeur consommé :

| Film | **ProtoFlix** | Jellyfin | Décodage seul (nous · Jellyfin) |
|---|---|---|---|
| Interstellar | **7,95 s · 53 s** | 8,32 s · 83 s | 5,87 s · 5,92 s |
| Forrest | **6,73 s · 39 s** | 6,76 s · 66 s | 5,49 s · 5,08 s |
| L'Odyssée HDR10 | **9,26 s · 65 s** | 9,63 s · 95 s | 6,81 s · 7,26 s |

- **Jamais plus lents** : 4 % devant sur Interstellar et L'Odyssée, à égalité sur Forrest (0,4 %).
- **Un tiers de processeur en moins** (32 à 40 %).
- **Le décodage HEVC fait l'essentiel du temps** (70 à 80 %). Sur Forrest, notre décodage à 6 fils va 8 % moins vite que celui de Jellyfin, qui en prend 12 ; nos tons rattrapent cet écart. Avec les fils par défaut de FFmpeg, nous passons à 6,58 s, mais à 62 s de processeur : le réglage du serveur est fait pour l'encodeur à côté (2026-11-29).
- **Profil** (`perf`, Forrest) : chez nous, 75 % du temps au décodage, 25 % aux filtres, dont `zimg` 10 %. Chez Jellyfin, `libswscale` 13 % et `tonemapx` 16 %.

**L'Intel N100 reste à mesurer.** D'autres bancs y tournaient pendant toute la séance : rien n'y a été chronométré.

**Verdict.** La phrase du site est fausse aujourd'hui. Sur le processeur seul, le filtre de tons est 22 à 38 % plus rapide que celui de Jellyfin, pic de chaque scène compris. La chaîne entière va aussi vite ou plus vite, avec un tiers de processeur en moins. Aucun changement du filtre n'était nécessaire.

## Base de données : index des écrans principaux (audit V1, zone 13, 2026-11-30)

Conditions : PC de développement (Windows), SQLite 3.50.4 par Python, un seul fil, meilleur temps de 5 passes. Base d'essai jetable faite avec les 56 migrations : 3 000 films, 100 séries de 3 saisons de 10 épisodes (6 000 fichiers, 30 000 flux), 5 000 lignes d'historique, 3 000 progressions. Une page fait 50 titres. Les temps sont ceux d'une base chaude. À refaire sur Zetta avec 50 000 titres.

| Requête | Avant | Après |
|---|---|---|
| Grille par date d'ajout (`ListItemsByAdded`) | 24,8 ms | 0,8 ms (filtre des bibliothèques sans son index, `+i.library_id`) |
| Grille par titre (`ListItemsByTitle`) | 19,1 ms | 1,4 ms (idem) |
| Grille par année (`ListItemsByYear`) | 20,6 ms | 1,7 ms (idem, et index `coalesce(year, 0)`, migration 00057) |
| « Continuer à regarder » (`ResumePoints`) | 64,6 ms | 1,6 ms (index `account_id, updated_at, item_id`, migration 00057) |
| Suppression d'un titre avec 80 000 lignes d'historique (mesure de la relecture) | 38 ms | 1,5 ms (index sur `item_id`) |

Le seul indice `+i.library_id`, sans l'index d'année, ralentit la grille par année (25,7 ms) : les deux vont ensemble.

Index de recherche (migration 00058, même base, 3 200 titres indexés, 200 mises à jour d'affilée) : effacer puis réécrire l'entrée d'un titre coûtait 2,48 ms, en lisant tout l'index (la colonne `item_id` de FTS5 n'est pas indexée). Par le numéro du titre (`search_keys`), cela coûte 0,19 ms. Le coût d'avant grandit avec la bibliothèque, celui d'après non. La migration a gardé les 3 200 entrées, et la recherche les trouve toujours.

Compression gzip du serveur (`compress.go`), sur le build du site du 2026-11-30 à 09:32 : le premier chargement lit 21 fichiers JS et CSS depuis `index.html`. Ils pèsent 675 Kio bruts et 209 Kio en gzip niveau 6 (celui du serveur), soit 3,2 fois moins à envoyer. Mesure faite par Python sur ce PC, sans réseau. Le gain sur une vraie 4G reste à mesurer (Lighthouse).

Sur Zetta (2026-11-30, Intel Core i5 M480 sans AVX, disque système Hitachi 5 400 tr/min, système au repos depuis 2 min), test `TestBrowseAndIndex50k` (`PROTOFLIX_BENCH=1`, compilé pour linux/amd64 v1). La base compte 50 000 films, 100 000 lignes d'historique sur 1 000 d'entre eux, et 20 000 progressions pour un compte ; elle est faite en 57 s. Avant et après sont mesurés sur la même base :

| Mesure | Avant | Après |
|---|---|---|
| Page de grille de 200 par date d'ajout | 774 ms (max 2,4 s) | 3,6 ms |
| Une entrée de l'index de recherche réécrite | 71,7 ms | 0,97 ms |
| « Continuer à regarder », 20 000 progressions | 398 ms | 1,9 ms |
| Titre avec 100 lignes d'historique supprimé | 47,1 ms | 5,2 ms |
| Tout le catalogue lu page par page, comme l'accueil web (250 pages de 200) | (≈ 250 × 774 ms, plus de 3 minutes) | 5,5 s |

Pour 50 000 titres à identifier, l'index de recherche coûtait à lui seul environ une heure d'écrivain sur cette machine (71,7 ms par titre) ; il en coûte maintenant moins d'une minute. Le web ne doit de toute façon plus lire tout le catalogue (confié à sa session).

Caches de SQLite sur Zetta (même machine, `TestPragmas50k`, même base de 50 000 films, cache du système vidé avant chaque réglage). « D'abord » est la première lecture, à froid ; « ensuite » est la médiane des 5 suivantes :

| Requête | Par défaut | Cache 16 Mio + mmap 256 Mio | Après `PRAGMA optimize` |
|---|---|---|---|
| Comptage de la grille (chaque titre vérifié) | 8,34 s / 637 ms | 2,85 s / 684 ms | 7,71 s / 634 ms |
| Page 250 de la grille (par décalage) | 3,05 s / 803 ms | 0,82 s / 813 ms | 3,22 s / 789 ms |
| Recherche « film 42 » | 168 ms / 3,3 ms | 41 ms / 1,4 ms | 183 ms / 4,7 ms |
| « Continuer à regarder » | 135 ms / 0,48 ms | 143 ms / 0,48 ms | 446 ms / 0,86 ms |

`PRAGMA optimize` a coûté 7,8 s sans rien gagner : il n'est pas lancé. Le `mmap` de 256 Mio est gardé pour les lecteurs de la base. À chaud, le comptage de la grille reste à environ 640 ms pour 50 000 titres : c'est le prochain point à régler (un total mis en cache).

Lot 1 de la zone 13 (V2, 2026-12-10), sur Zetta. La machine est maintenant un Samsung 300E (Intel Core i5-2450M, disque système Hitachi HTS543216L9A300 à 5 400 tr/min, Debian 13.8). Le système était au repos (charge 0,18 après 60 s d'attente). Les binaires de test sont compilés pour linux/amd64 v1 et lancés sous `nice` ; l'avant et l'après tournent sur la même machine, l'un après l'autre.

- **Total de la grille** (`TestGridTotal50k`, `PROTOFLIX_BENCH=1`). La base fait 50 000 films ; on mesure la première page de 50 avec son total, comme la demande un client, en 10 passes, à chaud.
  - Total compté à chaque fois (avant) : médiane 577 ms, au plus 593 ms.
  - Total gardé jusqu'au prochain changement du catalogue : médiane 3,6 ms, au plus 8,3 ms.
- **Import d'un serveur lié** (`TestLargeCatalog`, `PROTOFLIX_LARGE=1`). A a 10 000 films et 100 séries de 30 épisodes, soit 13 400 entrées en 27 pages ; B en a 5 000 à lui. On compare la version d'avant (HEAD 02f882ba) à celle d'après.
  - Première lecture, tout est nouveau : 25,4 s avant, 24,7 s après. C'est pareil : l'écriture domine.
  - Deuxième lecture, tout est connu : 2,47 s avant, 0,53 s après. La plus longue page passe de 193 à 112 ms. Chaque page ne relit plus tous les identifiants du lien.
  - Au redémarrage, l'ETag est maintenant gardé en base (migration 00070). Un lien qui n'a pas changé répond 304, et plus rien n'est relu ni écrit. Avant, chaque redémarrage refaisait la deuxième lecture complète, lien par lien. Le temps d'un aller-retour 304 n'est pas mesuré ici.
- **Plus de 32 766 variables SQLite** : rien à chronométrer, c'était une erreur. Le test `TestFilesUnderPastTheVariableLimit` (33 000 fichiers sous un titre, 2 flux chacun) échoue sans les lots de 4 000 et passe avec.

Lot 2 de la zone 13 (V2, 2026-12-10, 19:41), même machine (Zetta) et mêmes conditions que le lot 1 : charge sous 1 pendant 2 minutes et aucun FFmpeg avant de lancer, binaires linux/amd64 v1 sous `nice`, avant (le code commité, sans le lot 2) puis après, l'un derrière l'autre.

- **Musique** (`TestMusic48k`, `PROTOFLIX_BENCH=1`). La base compte 4 000 albums, 1 500 artistes et 48 000 morceaux, créés en 34 s. Chaque mesure est la médiane de 7 passes, à chaud.
  - Première page de 60 albums par date, total compté : 137 ms avant, 134 ms après. Page à 3 900 par titre : 144 ms et 141 ms. Le décalage profond ne coûte pas plus que la première page, donc pas de curseur.
  - Première page de 60 artistes, total compté : 141 ms avant, 142 ms après.
  - Même page, total gardé jusqu'au prochain changement du catalogue (le cas de toutes les pages après la première) : 75 ms pour les albums, 74 ms pour les artistes. Le comptage coûtait donc environ la moitié de chaque page.
  - Recherche de morceaux « love night » (20 résultats) : 54 ms avant comme après. La requête des titres d'albums par résultat est supprimée, mais elle ne pesait presque rien à côté du `LIKE`. Album « love » : 25 ms. Le `LIKE` reste, car 54 ms suffit : pas d'index de trigrammes pour les morceaux.
  - Liste de lecture de 100 morceaux pris dans 100 albums : 8,0 ms avant, 4,5 ms après, sans une requête par album.
- **Recherche musique par trigrammes** (V2, 2026-12-11, nuit ; migration 00074, `TestMusic48k`). Mesures sur la tour (5700G), pas sur Zetta, que le réseau local de la session ne joignait plus. D'autres sessions travaillaient sur la tour en même temps, donc les maxima sont bruités ; médianes de 7 passes à chaud. La même base de 48 000 morceaux, avec l'ancien `LIKE` (seuil des trigrammes forcé hors d'atteinte), puis avec l'index.
  - Morceaux « love night » (467 correspondances, 20 résultats) : 29,5 ms avant, 10,0 à 11,4 ms après selon les passes. Sur ce reste, l'index FTS5 seul prend 3,2 à 3,8 ms en `MATCH` sur la phrase (4,3 à 5,5 ms en `LIKE` sur la même table). Les résultats sont choisis d'abord sur des lignes étroites, puis seuls les 20 retenus reçoivent leurs fichiers et leurs flux.
  - Morceaux « love » (9 083 correspondances) : 114 ms avant, 20 ms après. Au-delà de 2 000 correspondances, les morceaux sont lus par ordre de titre (index `media_items_track_title`) jusqu'à la page. Sans ce chemin, l'index seul donnait 135 ms : pire qu'avant, car il fallait trier toutes les correspondances.
  - Morceaux « ght 7 » (783) : 33 ms avant, 11,6 ms après. Morceaux « nothing like it » (aucune) : 21 ms avant, 0,5 ms après.
  - Albums « love » : 15,5 ms avant, 10,1 ms après. Avec un seul index pour les morceaux et les albums, c'était 76 ms : d'où un index par sorte.
  - Artistes « iste 12 » : 79 ms avant, 9,0 ms après. Artistes « 12 », sous trois lettres et donc sans trigramme : 81 ms avant, 77 ms après. Ce temps est celui de la page d'artistes elle-même (79 ms sans texte), pas celui de la recherche.
  - L'objectif de 10 ms est atteint pour les textes rares et les albums, et frôlé pour « love night ». Les textes très courants restent à 20 ms. À refaire sur Zetta, qui donnait 54 ms avant.
- **Index des personnes** (`TestPeopleIndex50k`). 50 000 personnes. La base de la migration 70 est comparée à celle de la 71 (`people_keys`, entrées retrouvées par leur numéro).
  - 200 renommages : 56 ms chacun avant (11,2 s), 0,81 ms après (161 ms).
  - 1 000 suppressions : 83 ms chacune avant (1 min 23 s), 0,67 ms après (666 ms).
  - Avant, chaque déclencheur parcourait tout l'index plein texte, parce qu'il cherchait par une colonne non indexée.

Réveils du disque sur Zetta (2026-11-30, 13:10 → 16:10) : un ProtoFlix au repos, avec sa base sur le disque système (Hitachi) et une bibliothèque de 4 films (1,3 Go) sur le disque de données. Ce disque est un Seagate ST1000LM049 de 1 To, monté sur `/srv/data`. Il était remis en veille (`smartctl -s standby,now`) après chaque minute où on l'avait trouvé réveillé (`smartctl -n standby`). Sur 180 minutes, il s'est réveillé 4 minutes, en deux fois : à 13:43–13:44 et à 14:08–14:09. Ensuite, plus aucun réveil pendant 2 heures, malgré les passes horaires du gardien, la sonde des sources toutes les 2 minutes et le relevé des disques toutes les 10 minutes. Le journal du serveur ne montre rien à 13:43 ; à 14:08 tombe le relevé des disques du gardien, qui n'a réveillé le disque à aucune de ses autres heures. Les deux réveils ne sont donc pas attribués : ils viennent soit de la première heure du serveur (premières lectures, mise à jour des dates d'accès), soit d'un autre programme de Zetta. Un serveur au repos laisse donc dormir un disque mécanique.

Web (session web, 950eacd2), serveur jetable de 441 films, compilation de HEAD contre compilation d'après :
- accueil : 5 lectures `/items` et 81 ko avant, contre 6 lectures et 22 ko après ;
- musique : 1 813 composants redessinés en 10 s de lecture avant, contre 74 après (compté par un hook DevTools dans la compilation de production) ;
- copie complète de hls.js retirée : 578 ko (180 ko gzip).
Pas de Lighthouse : le temps jusqu'au premier affichage n'est pas mesuré.

Téléphone (session mobile, b9f0a985), Pixel 9 Pro, application de debug non signée, serveur coupé. Démarrage à froid avec `am start -W`, 10 lancements : médiane 652 → 635 ms, moyenne 659 → 636 ms, en déplaçant Firebase et la planification après la première image. APK de publication construit depuis un arbre propre, sans x86_64 : 17,6 → 12,5 Mo.

### Pixel 6 : limiter FFmpeg aux gros cœurs (2026-11-30, matin)

Travail d'un agent, pour confirmer la piste de la nuit. FFmpeg déployé (`/opt/protoflix-test/ffmpeg`, 9.1-protoflix de 09:23), lancé à la main en root, sans le serveur. « Gros cœurs » : `taskset -c 4-7` (deux A76, deux X1). « Tous » : les huit cœurs, comme aujourd'hui. Commandes du serveur : x264 `veryfast` CRF 15 sous 4 Mb/s, 8 fils, décodage 4 fils, `zscale`, son 5.1 AAC 640 kb/s ; chaîne MFC avec 10 tampons ; son seul avec la vidéo copiée. Sortie HLS fMP4.

Conditions : 3 passes alternées par cas, médianes. Chaque passe part à 50-51 °C (le Pixel refroidit entre deux). Avant chaque passe, l'agent vérifiait que personne ne regardait : il a attendu 13 fois. Température : maximum des trois grappes, relevé toutes les 0,5 s. Processeur : temps utilisateur + système de FFmpeg. Le Pixel est sur le hub, la batterie ne dit rien de la consommation : pas de mesure d'énergie.

**x264, une conversion seule, 30 s de 1080p H.264 vers 720p, sans rythme** (durée · processeur · pic) :

| Extrait | Tous | Gros cœurs |
|---|---|---|
| Parfaits | 13,30 s · 82,9 s · 87 °C | 13,90 s · 52,8 s · 86 °C |
| Imitation Game | 12,72 s · 77,0 s · 87 °C | 13,00 s · 48,7 s · 86 °C |
| Avengers Encore | 15,45 s · 96,3 s · 88 °C | 16,00 s · 60,4 s · 87 °C |
| Max et Léon | 9,48 s · 56,2 s · 83 °C | 9,31 s · 34,2 s · 83 °C |

36 à 39 % de processeur en moins, mais 2 à 4 % plus lent (sauf Max et Léon), et pas plus frais.

**Au rythme de la lecture** (`-readrate 1.5`, 60 s de Parfaits, ce que fait le serveur après la première minute) : 40,4 s des deux côtés, 103 s de processeur contre 158 s. Mais **3 °C de plus** : 77 °C en moyenne contre 74 °C, pic 86 °C contre 82 °C (médianes). Les secondes gagnées étaient des secondes de petits cœurs, qui coûtent peu. Sur les gros cœurs seuls, l'X1 et l'A76 tournent plus vite et chauffent plus.

**Plusieurs conversions x264 à la fois** (durée de l'ensemble) :

| | Tous | Gros cœurs |
|---|---|---|
| 2 × Parfaits, 30 s | 25,8 s | 29,3 s (+14 %) |
| 2 × Imitation, 30 s | 24,5 s | 27,2 s (+11 %) |
| 3 × Parfaits, 30 s | 43,3 s | 48,6 s (+12 %) |
| 3 × Imitation, 30 s | 40,7 s | 43,1 s (+6 %) |
| 2 × Parfaits, 60 s au rythme | 61,2 s | 68,6 s (+12 %) |

Au rythme, deux conversions sur les gros cœurs tombent sous le temps réel (68,6 s pour 60 s de film). Sur tous les cœurs, elles le tiennent tout juste. Une conversion gardée sur les gros cœurs et une libre : la première finit en 42-43 s, la seconde en 62-66 s, sous le temps réel elle aussi.

**Chaîne MFC** (4K vers 1080p, décodage et encodage MFC, G2D) : même durée, 6 à 16 % de processeur en moins, même température.
- Heart, 30 s : 7,05 contre 6,96 s ; 7,7 contre 7,2 s de processeur ; pic 58 °C des deux côtés.
- Interstellar, 30 s : 7,88 contre 7,84 s ; 12,6 contre 10,8 s ; pic 59 °C des deux côtés.
- Interstellar, 90 s au rythme : 42,9 contre 36,8 s de processeur ; 55-56 °C en moyenne des deux côtés.
- 3 × Heart à la fois : 20,4 s des deux côtés ; 26,8 contre 22,5 s de processeur.

**Son seul** (vidéo copiée, 5.1 vers AAC 640 kb/s, fils automatiques) : plus rapide, moins de processeur. Le patch `0032` écarte déjà les aides de l'AAC des petits cœurs ; le fil de l'encodeur, lui, pouvait encore y tomber.
- Parfaits (AC3) : 1,35 contre 1,22 s ; 4,0 contre 2,8 s de processeur.
- Imitation (AC3) : 1,54 contre 1,23 s ; 4,7 contre 2,9 s.
- Heart (E-AC3) : 1,83 contre 1,31 s ; 5,1 contre 3,1 s.
- 3 × Heart à la fois : même durée, 12,8 contre 8,7 s de processeur.
- Heart, 90 s au rythme : 40,7 contre 33,4 s de processeur ; 51 °C en moyenne des deux côtés.
- Pics : 62-64 °C contre 64-65 °C.

**Même sortie.** Sans rythme, Parfaits et Imitation donnent chacun un seul MD5 sur leurs 42 sorties : seules ou à plusieurs, gros cœurs, tous, ou mélangés. Au rythme, les 24 sorties de Parfaits ont aussi un seul MD5. Le son seul aussi, sur ses trois extraits. Avengers et Max et Léon changent de MD5 à chaque passe, même sur tous les cœurs : x264 avec plafond (VBV) et plusieurs fils dépend de l'ordre où les fils finissent. Sans `-maxrate`/`-bufsize`, leurs sorties sont identiques, gros cœurs ou non. L'encodeur MFC ne refait jamais deux fois la même vidéo. Son son est identique, sauf la durée des deux derniers paquets d'Interstellar, qui suit la fin de la vidéo (des deux côtés).

**Ce que fait le serveur** (`claimCPUs`, `transcoding/ffmpeg/cpus.go`) : une lecture qui démarre seule, et dont le processeur ne fait pas l'image (son seul, vidéo copiée, ou image entièrement au MFC et au G2D), part sur les cœurs rapides. Pas x264 : plus chaud au rythme, plus lent à plusieurs. Les cœurs rapides viennent de `cpu_capacity`, avec la règle du patch `0032` : on écarte les plus lents s'ils valent au plus la moitié des plus rapides. Le Pixel 6 donne 4-7. Sur x86 et sur les Intel hybrides (E-cores au-dessus de la moitié), rien ne change. Le masque est posé sur le fil qui lance FFmpeg, juste le temps du `fork` : tous les fils de FFmpeg en héritent. Le service média donne à son moteur les cœurs de son appelant.

**Piste trouvée en passant, à suivre** : au rythme de la lecture, le pool de fils de l'AAC (patches `0028`-`0030`) double le processeur du son seul. Heart, 90 s de 5.1 à 1,5× : 42,1 s de processeur avec les fils automatiques, 19,6 s avec `-threads:a 1`. Même MD5. Sans rythme, le pool reste plus rapide (README, AAC NEON).

### Audit V1, zone 12 : nos patchs corrigés (2026-11-30)

Travail d'un agent, sur les constats de la relecture des patchs (`docs/security/audit-v1.md`, zone 12). Les corrections sont minimales. Là où le chemin est légitime, le son et l'image sortent identiques.

**Ce qui change :**
- **`0013` (AV1 BigOcean du Pixel 6)** :
  - le tampon d'entrée est demandé à la taille du paquet plus 64 octets de marge (`AV_INPUT_BUFFER_PADDING_SIZE`), puis refusé s'il revient plus petit. Avant, un AV1 piégé faisait écrire 64 octets au-delà de la projection ;
  - la géométrie envoyée par le démon est vérifiée : largeur et hauteur non nulles et valides, pas d'au moins une ligne (et au plus `INT_MAX`), les deux plans dans la projection, sans chevauchement ;
  - chaque projection d'image vit dans un `AVBufferRef`, que gardent les images sorties. Un tampon que le démon remplace n'est démonté qu'après la dernière image qui le lit (avant : `munmap` sous des images encore en vol) ;
  - le socket doit être tenu par root ou par notre compte (`SO_PEERCRED`), sinon repli sur libdav1d ;
  - au passage, une image dont la création échouait à moitié ne libère plus un contexte encore référencé.
- **`0014`** : une lecture au processeur d'une image en dma-buf est fermée par `DMA_BUF_SYNC_END`.
- **`0010`** : `scale_g2d` ne ferme plus le descripteur 0 après un format de sortie refusé.
- **`0012`** : les réponses gardées sur les projections V4L2 (chemin USERPTR) sont oubliées à chaque nouvelle configuration de l'entrée.
- **`0005`** : un tampon CAPTURE d'encodeur est rendu au pilote même quand le paquet n'a pas pu être fait.
- **`0024`** : le verrou des imports VAAPI est créé à l'initialisation du contexte Vulkan, plus au premier import, où deux fils pouvaient le créer à la fois. Chaque surface gardée tient une référence sur le contexte VAAPI d'origine : son adresse ne peut plus être reprise par un autre.
- **`0027`** : `ff_lpc_init` remet les poids de Hann à zéro avant toute allocation qui peut échouer, et libère ceux d'une initialisation précédente.
- **`0028`** : `ff_aac_pool_run` vérifie que le nombre de tâches tient sur 20 bits. Un fil endormi voit aussi l'arrêt de la réserve, même si le compteur de lots a fait le tour.
- **`0030`** : les MDCT des fils d'aide sont appelées par les fonctions du fil principal. On vérifie maintenant à l'ouverture que ce sont bien les mêmes ; sinon, un seul fil.
- **`0011`** et **`0029`** : seul le contexte de leurs hunks est refait.

**Vérifiés sans changement :**
- `0029` : `nmr_solve` n'a que des tampons locaux, et chaque treillis écrit son propre `chosen[]`.
- `0030` : les tâches ne modifient que l'état psychoacoustique de leur canal. La TNS (qui partage `s->lpc`) reste sur le fil principal.
- `0032` : `HAVE_PTHREAD_SETAFFINITY_NP` et `HAVE_SCHED_GETAFFINITY` sont bien définis. Le code est présent dans les FFmpeg amd64 et arm64 de `ffmpeg.sh`.

**Contrôles :**
- La série complète s'applique dans l'ordre comme le fait `build.sh`. Elle donne exactement l'arbre corrigé, avec le même flou qu'avant (seulement dans les parties inchangées de `0010`).
- AAC, portable (GCC 15), `exact.sh` : 136 fichiers sur 136 identiques à FFmpeg 9.1 d'origine, avec 1, 2, 4 fils et en automatique.
- AAC sous ThreadSanitizer (portable, GCC 15, `--toolchain=gcc-tsan`) : 15 encodages avec 4 fils, 2 fils et en automatique (5.1 à 640 kb/s, Heart et Interstellar en 5.1 et en stéréo, 128 kb/s, VBR `-q:a 2`). **Aucun avertissement**. Les sorties sont identiques à celles de la construction normale. Pour vérifier l'instrumentation, un programme témoin avec une course voulue est bien signalé.
- Pixel 6 (`~/cmp/av1-4k.mkv` du N100, 4K 10 bits, 240 images), le FFmpeg déployé contre le FFmpeg corrigé (`ffmpeg.sh` arm64), personne ne regardait :
  - `av1_bigocean` avec `bigocean_cpu=1` : `framemd5` identiques, sur trois passes ;
  - par `scale_g2d` (1920 de large, `input=auto` et `input=copy`, ce dernier passant par la lecture au processeur de `0014`) : `framemd5` identiques ;
  - le socket du démon est accepté (root) ;
  - format de sortie refusé : `strace` montre un `close(0)` avec l'ancien FFmpeg, plus aucun avec le nouveau ;
  - avec `bigocean_cpu=0`, une lecture au processeur n'est pas déterministe, déjà avec le FFmpeg déployé (deux passes donnent deux `framemd5` différents) : les caches ne sont pas invalidés, c'est voulu. Ce cas n'est pas un critère.
- `deploy/package/ffmpeg.sh` sur une copie (`git archive HEAD engine/ffmpeg` plus les patchs corrigés) se construit sans erreur, en amd64 comme en arm64 (amd64 : 78 min, la machine étant prise par d'autres constructions).

**Non fait :**
- `0013` fait aussi un `DMA_BUF_SYNC_START|READ` sans `END` sur chaque image du bloc. L'ajouter, à la libération de l'image, coûterait une seconde maintenance des caches par image 4K sur le chemin chaud. Avec le tas « system », ce `END` n'a pas d'autre effet. Laissé tel quel, à mesurer si on le veut.
- Le cache des projections de `0012` n'est vidé qu'à une nouvelle configuration de l'entrée. Une réponse fausse demanderait qu'une image hors V4L2 reprenne l'adresse et la taille exactes d'un tampon V4L2 libéré, dans la même configuration. Le décodeur v4l2m2m ne sort que des tampons V4L2.

## Durcissement, composants, veille et fuzzing (audit V1, zone 12.3, 2026-11-30)

L'audit V1 relevait quatre manques dans la construction de FFmpeg. Voici ce qui change, et ce que cela coûte.

### Les options de durcissement

**Ce qui change :** `build.sh` compile FFmpeg et toutes les bibliothèques qu'il construit avec ces options :
- `-fstack-protector-strong` : une sentinelle sur la pile des fonctions qui ont des tableaux ;
- `-D_FORTIFY_SOURCE=2` : les copies de la libc vérifiées quand la taille est connue. Tout est compilé en `-O2` ou `-O3`, ce qu'il faut pour que l'option agisse ;
- `-fstack-clash-protection` : la pile sondée page par page ;
- `-fcf-protection` sur x86-64, `-mbranch-protection=standard` sur arm64 : les marques de flot de contrôle (CET ; BTI et PAC) ;
- `-Wl,-z,relro,-z,now` : la table des adresses en lecture seule, résolue au démarrage.

Sont concernés FFmpeg, dav1d, x264, Chromaprint, et, sur x86-64, libva, gmmlib, le pilote iHD, libvpl et le runtime QSV. Les bibliothèques prises à Debian (x265, zimg, LAME, Vorbis…) restent comme Debian les construit.

**Pourquoi pas `--toolchain=hardened` :** FFmpeg 9.1 l'a toujours. Mais il met la sentinelle sur toutes les fonctions (`-fstack-protector-all`) et ajoute `-fno-strict-overflow`. Il n'a ni la protection contre les chocs de pile, ni CET.

**Une limite :** les marques CET et BTI sont émises dans le code C. Mais l'assembleur de FFmpeg et d'x264 ne les porte pas, ni celui de dav1d sur x86-64. Les programmes ne sont donc pas marqués pour que le noyau les impose. Sur le Pixel 6 (ARMv8.2), les instructions PAC ne font rien.

**Un garde-fou :** `build.sh` s'arrête si `ffmpeg` ou `ffprobe` perd RELRO, BIND_NOW, la sentinelle ou les appels fortifiés.

**Vérifié avec readelf** (à la manière de checksec), sur les paquets construits :

| amd64 | RELRO | Sentinelle | Appels fortifiés |
|---|---|---|---|
| `ffmpeg`, `ffprobe` avant | partiel | non | 0 |
| `ffmpeg`, `ffprobe` après | **complet** | **oui** | **9** |
| libva, libva-drm avant | partiel | non | 0 |
| libva, libva-drm après | complet | oui | 5 et 0 |
| gmmlib avant → après | partiel → complet | oui | 0 |
| runtime QSV (`libmfx-gen`) avant → après | complet | non → **oui** | 0 → 5 |
| pilote iHD avant → après | complet | non → **oui** | 0 → 8 |

Dans les bibliothèques statiques, les marques CET sont dans 21 objets sur 21 pour Chromaprint, 52 sur 99 pour dav1d et 59 sur 86 pour x264 : les autres sont de l'assembleur. Une sentinelle n'est posée que là où une fonction a un tableau sur la pile : 8 objets de Chromaprint, 24 de dav1d, 33 d'x264. Les bibliothèques de Debian ne changent pas : zimg et libnuma restent en RELRO partiel.

**Sur arm64 (compilation croisée)**, `ffmpeg` et `ffprobe` passent de même du RELRO partiel, sans sentinelle ni appel fortifié, au **RELRO complet, avec sentinelle et 9 appels fortifiés**. Les marques BTI sont dans tous les objets de dav1d (72 sur 72), car son assembleur les porte, dans 61 objets d'x264 sur 87 et dans les 21 de Chromaprint.

**La taille :** `ffmpeg` grossit de 1,1 % sur amd64 (24,56 → 24,82 Mo) et de 1,7 % sur arm64 (19,68 → 20,01 Mo).

### Le coût, mesuré

Sur le portable Ryzen 5 5600H (Ubuntu live, sur secteur, en Wi-Fi), rien d'autre ne tournait : le banc attend, et écarte un tour, si un autre FFmpeg tourne. L'ancien FFmpeg (HEAD, cache 32317056fc5b39e7) et le nouveau (d092a21c49f94971) sont lancés en alternance. Le premier tour est écarté, puis on prend la médiane de 7 tours. La série est faite deux fois. Les chaînes sont celles du serveur :
- **x264 :** 20 s d'Interstellar 4K HDR10, `zscale` vers 1080p, `tonemap_protoflix` (pic 1242, dynamique), x264 `veryfast` CRF 15 plafonné, 12 fils ;
- **AAC :** 5.1 à 640 kb/s, 60 s de son en float (48 kHz) ;
- **HEVC :** décodage seul de 20 s d'Interstellar 4K, 6 fils.

| Chaîne | Série | Ancien (s) | Durci (s) | Écart (durée) | Écart (temps processeur) |
|---|---|---|---|---|---|
| x264 4K HDR → 1080p, tons | 1 | 8,833 | 8,825 | −0,1 % | −0,4 % |
| | 2 | 8,894 | 8,918 | +0,3 % | −0,3 % |
| AAC 5.1, 640 kb/s | 1 | 0,925 | 0,920 | −0,5 % | −0,5 % |
| | 2 | 0,929 | 0,920 | −0,9 % | −1,0 % |
| Décodage HEVC 4K | 1 | 4,633 | 4,595 | −0,8 % | −0,8 % |
| | 2 | 4,566 | 4,577 | +0,3 % | +0,5 % |

**Le durcissement ne coûte rien de mesurable.** Les écarts restent sous 1 %, changent de signe d'une série à l'autre et restent dans l'étendue des mesures. Aucune option n'est donc retirée, pour aucune bibliothèque. Le Pixel n'a pas été mesuré. Sur ses cœurs (ARMv8.2), les instructions PAC et BTI ne font rien, et le reste des options est le même que sur x86-64.

**Les sorties sont identiques au bit près** entre l'ancien et le nouveau FFmpeg :

| Sortie | Ancien | Durci |
|---|---|---|
| chaîne x264 (un fil x264), `framemd5` des paquets | `55fc8145…` | `55fc8145…` |
| AAC 5.1, `framemd5` des paquets | `e548011e…` | `e548011e…` |
| décodage HEVC, `framemd5` des images | `6b62a25f…` | `6b62a25f…` |

**Pour x264, l'identité se vérifie sur un seul fil.** Avec le plafond de débit (`-maxrate`) et 12 fils, x264 dépend du rythme des fils. Le même programme donne alors un flux différent d'une fois à l'autre : 3 essais, 3 flux. Sans plafond, ou sur un fil, il est stable. Ce n'est pas lié au durcissement : l'ancien FFmpeg fait de même.

### Les décodeurs anciens : gardés et durcis

**Le propriétaire garde tout (2026-11-30).** ProtoFlix doit lire ce qu'une bibliothèque contient, vieux fichiers compris. Aucun décodeur n'est donc retiré. Ceux qu'on proposait d'ôter sont durcis à la place.

**Ce qui avait été retiré revient :**
- **TAK et Shorten,** avec leurs démuxeurs (`tak`, `shorten`) : il n'en manquait pas d'autre pour qu'ils servent ;
- **JPEG-LS et Targa.**

**La liste discutée ici est tranchée : tout reste.** Cela vaut pour `jpeg2000`, `indeo4` et `indeo5`, `h261`, les codecs de téléphonie (`g723_1`, `g729`, `adpcm_g722`, `adpcm_g726`, `gsm`, `gsm_ms`), `wmv3image` et `vc1image`, `mp3on4` et `mp3adu`, `atrac3p`, `wmavoice` et `tiff`.

**Le durcissement :**
- comme tout décodeur, ils tournent confinés (Landlock et seccomp, ou le service média) ;
- ils passent au fuzzing, avec les harnais de FFmpeg (`fuzz/decoders.sh`) ;
- deux défauts trouvés sont corrigés, par les patchs 0060 (Shorten) et 0061 (JPEG 2000).

Les détails et les mesures sont dans « Plus de formats lus ».

### La veille, planifiée

**`watch.sh` surveille désormais aussi :**
- Chromaprint ;
- Media3, dont l'extension FFmpeg part dans les applications. Les versions candidates sont écartées : GitHub présente 1.12.0-rc01 comme la dernière ;
- le NDK qui compile les décodeurs des applications. Une version corrective du même NDK est à prendre ; un NDK plus récent est à évaluer.

**Il sort en 2 quand une source ne répond pas.** Avant, une panne de réseau passait pour « tout est à jour ».

**Un défaut corrigé :** depuis l'ajout des pilotes Intel (2026-11-28), la boucle réutilisait `$1`. La vérification des bibliothèques Debian lisait alors un nom de dépôt au lieu de `BUNDLED.txt`. Hors de Debian 12, cette vérification est sautée, et le script le dit.

**Ce qu'elle a trouvé le 2026-11-30 :** **NDK r27d** est sorti (nous : r27c), une version corrective à prendre. Le NDK r30 existe aussi. Le reste est à jour, bibliothèques Debian comprises (vérifié dans un conteneur Debian 12).

**La planification proposée :** `deploy/systemd/protoflix-ffmpeg-watch.timer` et `.service`, une fois par jour. Le service lit un clone du dépôt et le `BUNDLED.txt` de la dernière version, sous un compte à part. Il n'a que le réseau et le droit d'écrire dans le clone. L'unité échoue quand quelque chose est plus récent, ou quand une source ne répond pas. Rien n'est activé nulle part : reste à choisir la machine et l'alerte (OnFailure, courriel).

### Le fuzzing des lecteurs de nos correctifs

**Trois cibles nouvelles,** sous AddressSanitizer et UndefinedBehaviorSanitizer :
- `fuzz/sei_fuzz.c` : les SEI HDR10 du 0009 ;
- `fuzz/startcode_fuzz.c` : la recherche des codes de début du 0006 ;
- `fuzz/av1_fuzz.c` : `leb128`, `lire_hdr` et `obu_seq` du 0013.

**Le code testé est celui des correctifs.** `fuzz/extract.sh` le tire du fichier `.patch`, et `fuzz/parsers.sh` construit et lance les trois. Chaque entrée est copiée dans un tampon de sa taille exacte. Une entrée qui fait échouer est gardée (`crash.bin`) et se rejoue.

**Ce qui est vérifié en plus de la mémoire :**
- pour le 0006, la sortie tient dans les 2 × la taille promis, et ne contient que des ensembles de paramètres ;
- pour le 0013, le décalage rendu reste dans le paquet.

**Les résultats,** avec les correctifs de HEAD (abec27b8), dans un conteneur Debian 12 limité à 1 cœur :

| Cible | Entrées | Chemin atteint | Erreurs |
|---|---|---|---|
| SEI (0009) | 33 millions | 1 paquet sur 3 avec mastering display | 0 |
| codes de début (0006) | 33 millions | 62 % des paquets rendent des ensembles de paramètres, 45 millions vérifiés | 0 |
| OBU AV1 (0013) | 33 millions | 18 % avec entête de séquence, 15 % avec métadonnées HDR | 0 |

Environ 3 minutes par cible pour 30 millions d'entrées. Pour vérifier le banc, on a introduit une lecture d'un octet de trop dans le 0006 : elle est trouvée en moins d'une seconde, et `crash.bin` la rejoue.

**Un piège :** sur un noyau à 32 bits d'aléa mmap (WSL2 6.x, Ubuntu 24.04), les sanitiseurs de gcc 12 bouclent parfois avant `main`, sur « AddressSanitizer:DEADLYSIGNAL ». `parsers.sh` lance donc les cibles sans aléa (`setarch -R`) quand c'est permis.

**Pas encore couvert :** les messages du démon du 0013 (`traiter_message`, `sortir_image`). Ils demandent son socket et ses dma-bufs. Leurs vérifications devraient devenir des fonctions pures, que la même cible prendrait.

**`tone.sh` et `dovi.sh`** demandent maintenant un FFmpeg sous UBSan aussi. Un comportement indéfini dans notre filtre compte comme une erreur, et l'entrée est gardée (`keep-*`). Celui du code de FFmpeg est compté à part (`ub.log`). Ils n'ont pas été relancés ici : il faut une construction de FFmpeg sous sanitiseurs.

### Les pires images de heart-50 : l'avance d'x264 (2026-11-30)

Sur heart-50, au N100, nos 5 % pires images étaient au niveau de Jellyfin (85,70 contre 85,85, section précédente). Recherche de la cause, puis vérification sur toutes les scènes.

**Conditions.** Mesure de l'étape A, comme `bench/embyq.py` : notre image juste avant l'encodage (FFV1 sans perte, `zscale` bicubique), encodée par x264 comme le serveur (`veryfast`, CRF 15, plafond 8 Mb/s, réserve 16 Mb, `subme=3:trellis=1:me=dia`, 4 fils, nos images clés). Encodages sur le N100 (`~/cmp/ff-main`, `nice`). Note sur le PC de développement (FFmpeg 9.0.2 de Gyan, `vmaf_v0.6.1`, 4 fils, luminance seule). Travail dans `~/cmp/pires5`. Débit fait (kb/s) · VMAF moyen / 5 % pires.

**Le bruit.** Le même encodage à 4 fils, refait quatre fois : 85,45, 85,70, 85,72 et 85,98 sur les pires images. Notre écart avec Jellyfin (85,85) était donc dans le bruit. Mais nous étions à égalité, pas devant.

**La cause.** Nos pires images sont les images 17 à 23 et 39 à 51 (0,7 à 2,1 s). Le début de la scène est facile : à CRF 15, x264 y dépense 18,5 Mb/s pendant la première demi-seconde (VMAF 99,4). La réserve du plafond est alors vidée. Le passage difficile arrive à 0,7 s : il n'a plus que 8,4 à 8,8 Mb/s, et tombe à 80-85. Avec `rc-lookahead=10` (celui de `veryfast`), x264 voit 10 images d'avance seulement. Il ne voit pas venir le passage difficile. Les pires images de Jellyfin sont ailleurs, réparties sur la scène. Sur ce passage, il dépense 12 Mb/s : son plafond est de 11,36 Mb/s.

**Les pistes, sur heart-50** (une mesure chacune ; le bruit est d'environ ±0,3) :

| Piste | Réglage | Débit · VMAF |
|---|---|---|
| Référence | réglage du serveur | 8 617 · 96,87 / 85,45 |
| Jellyfin | son encodage, contre sa propre image | 6 099 · 92,55 / 85,85 |
| Recherche de mouvement | `me=hex` | 8 583 · 96,91 / 85,57 |
| | ancien `subme=4` | 8 623 · 95,95 / 80,34 |
| | `veryfast` seul | 8 602 · 95,46 / 79,62 |
| Fils | 1 / 2 / 8 / 12 | 85,52 / 85,75 / 86,20 / 85,92 et 87,22 |
| Réserve (VBV) | 1× le plafond | 8 267 · 96,66 / 85,40 |
| | 3× | 8 938 · 97,07 / 86,24 |
| | 4× | 9 266 · 97,19 / 86,55 |
| | `vbv-init=0.5` | 7 952 · 95,96 / 79,90 |
| | CRF 18 / CRF 20 | 85,56 / 85,74 |
| | plafond de Jellyfin (11,36 Mb/s) | 12 144 · 98,61 / 92,85 |
| Images clés | `scenecut=0` | 8 633 · 96,87 / 84,54 |
| AQ, psy | `aq-mode=2` / `aq-mode=3` | 85,28 / 84,32 |
| | `aq-strength=0.6` | 8 545 · 97,44 / 86,86 |
| | `psy-rd=0:0` | 8 619 · 96,93 / 85,31 |
| Avance | `rc-lookahead=15` | 8 648 · 97,23 / 88,08 |
| | `rc-lookahead=20` | 8 649 · **97,56 / 91,37** |
| | `rc-lookahead=30` | 8 654 · 97,67 / 91,60 |
| | `rc-lookahead=40` | 8 626 · 97,76 / 91,79 |
| | `mbtree=0` | 8 602 · 96,58 / 86,21 |
| | `rc-lookahead=20:mbtree=0` | 8 607 · 97,19 / 90,97 |
| | `qcomp=0.7` | 8 584 · 96,87 / 86,31 |

- **Seule l'avance change le résultat.** Avec 20 images, x264 garde de la réserve au début : 14,3 Mb/s la première demi-seconde, puis 10 à 11,5 sur le passage difficile. Les pires images passent de 85,5 à 91,4. Le gain reste sans `mbtree` : il vient du contrôle de la réserve, pas de l'arbre.
- `me=dia` n'y est pour rien (`me=hex` : 85,57). Le nombre de fils non plus. Une réserve plus grande gagne un peu, mais dépasse le plafond donné au client. Le CRF ne change rien : c'est la réserve qui limite.
- Avec `rc-lookahead=20`, le nombre de fils compte peu : 2 fils 91,55 ; 8 fils 90,46 ; 12 fils 89,92 (30 : 90,77 ; 40 : 91,08).

**Les 15 scènes d'`embyq`, N100, 4 fils, plafonds réels** (8 Mb/s ; 3,50 pour Forrest, 5,43 pour Interstellar, 6,39 pour L'Odyssée DV). `rc-lookahead=15` : moyenne de deux passes (elles diffèrent de 0,4 au plus, 0,15 hors odydv-10). Entre parenthèses, l'écart sur les pires images avec le réglage actuel :

| Scène | Jellyfin | Réglage actuel (10) | 15 (deux passes) | 20 |
|---|---|---|---|---|
| heart-10 | 88,76 / 85,50 | 8 390 · 95,54 / 93,96 | 8 618 · 95,64 / 94,12 (+0,16) | 8 613 · 95,66 / 94,49 (+0,53) |
| heart-50 | 92,55 / 85,85 | 8 615 · 96,94 / 85,72 | 8 624 · 97,21 / 87,88 (+2,16) | 8 642 · 97,55 / 91,33 (+5,61) |
| heart-90 | 90,74 / 83,81 | 8 290 · 98,88 / 94,49 | 8 472 · 98,89 / 94,46 (-0,03) | 8 539 · 98,90 / 94,46 (-0,03) |
| forrest-10 | 89,95 / 86,43 | 3 769 · 96,78 / 93,80 | 3 766 · 96,88 / 94,35 (+0,55) | 3 764 · 96,95 / 95,01 (+1,21) |
| forrest-50 | 91,73 / 84,30 | 3 779 · 98,13 / 93,61 | 3 780 · 98,17 / 93,60 (-0,01) | 3 780 · 98,19 / 93,85 (+0,24) |
| forrest-90 | 89,91 / 85,76 | 3 741 · 96,70 / 93,41 | 3 716 · 96,76 / 93,74 (+0,33) | 3 715 · 96,79 / 93,79 (+0,38) |
| inter-10 | 94,76 / 90,56 | 5 848 · 99,47 / 97,12 | 5 851 · 99,46 / 97,06 (-0,06) | 5 853 · 99,45 / 97,13 (+0,01) |
| inter-50 | 92,04 / 89,80 | 4 421 · 96,57 / 95,53 | 4 600 · 96,62 / 95,78 (+0,25) | 4 696 · 96,68 / 95,89 (+0,36) |
| inter-90 | 92,66 / 89,35 | 5 753 · 97,79 / 95,91 | 5 767 · 97,84 / 96,03 (+0,12) | 5 769 · 97,83 / 95,98 (+0,07) |
| ody10-10 | 89,91 / 82,23 | 8 634 · 97,37 / 91,69 | 8 644 · 97,45 / 92,83 (+1,14) | 8 656 · 97,53 / 93,37 (+1,68) |
| ody10-50 | 87,65 / 82,90 | 8 601 · 97,33 / 93,45 | 8 602 · 97,34 / 93,39 (-0,06) | 8 605 · 97,40 / 93,49 (+0,04) |
| ody10-90 | 88,03 / 84,11 | 8 586 · 96,45 / 93,66 | 8 594 · 96,45 / 93,52 (-0,14) | 8 599 · 96,48 / 93,62 (-0,04) |
| odydv-10 | 88,29 / 82,46 | 6 886 · 94,12 / 87,33 | 6 879 · 94,20 / 87,46 (+0,13) | 6 891 · 94,23 / 87,82 (+0,49) |
| odydv-50 | 87,35 / 82,20 | 6 863 · 96,20 / 92,05 | 6 862 · 96,31 / 92,44 (+0,39) | 6 856 · 96,33 / 92,80 (+0,75) |
| odydv-90 | 88,16 / 84,12 | 6 505 · 95,53 / 93,14 | 6 594 · 95,62 / 93,32 (+0,18) | 6 607 · 95,67 / 93,43 (+0,29) |

- **20 ne perd nulle part au-delà du bruit** (au pire −0,04) et gagne jusqu'à +5,61 sur les pires images. Jellyfin reste derrière de 5,4 points au moins (odydv-10).
- **15 ne perd nulle part non plus** (au pire −0,14), mais gagne moitié moins : +2,16 sur heart-50, +1,14 sur ody10-10.
- `rc-lookahead=30` (une passe) : 91,61 sur heart-50, mais ody10-50 −0,37.

**Le portable, 12 fils** (Ryzen 5 5600H, Ubuntu live, `bench/cpu_vmaf.py`, ses plafonds : 8 Mb/s pour Heart, 3,5 pour Forrest et Interstellar, 6,5 pour Parfaits). Moyenne de deux passes par réglage. D'autres agents tournaient en même temps : la qualité n'en dépend pas.

| Scène | Réglage actuel (10) | 15 | 20 |
|---|---|---|---|
| heart-10 | 7 998 · 95,39 / 93,03 | 8 316 · 95,54 / 93,62 (+0,59) | 8 580 · 95,65 / 94,25 (+1,21) |
| heart-50 | 8 541 · 96,78 / 86,98 | 8 586 · 96,91 / 87,30 (+0,31) | 8 554 · 97,13 / 89,14 (+2,16) |
| heart-90 | 8 062 · 98,78 / 94,46 | 8 132 · 98,78 / 94,48 (+0,02) | 8 184 · 98,77 / 94,52 (+0,06) |
| forrest-10 | 3 702 · 96,68 / 94,40 | 3 694 · 96,75 / 94,23 (-0,17) | 3 687 · 96,80 / 93,84 (-0,56) |
| forrest-50 | 3 753 · 98,03 / 93,35 | 3 750 · 98,03 / 93,41 (+0,07) | 3 746 · 98,03 / 93,36 (+0,02) |
| forrest-90 | 3 688 · 96,65 / 93,52 | 3 642 · 96,66 / 93,13 (-0,39) | 3 679 · 96,70 / 93,50 (-0,02) |
| inter-10 | 3 720 · 98,52 / 95,31 | 3 735 · 98,52 / 95,22 (-0,08) | 3 741 · 98,51 / 94,35 (-0,96) |
| inter-50 | 3 588 · 96,35 / 95,40 | 3 540 · 96,37 / 95,44 (+0,04) | 3 530 · 96,35 / 95,37 (-0,04) |
| inter-90 | 3 638 · 96,85 / 94,48 | 3 640 · 96,84 / 94,38 (-0,10) | 3 665 · 96,85 / 94,04 (-0,44) |
| parfaits-10 | 6 920 · 95,84 / 91,70 | 6 938 · 95,80 / 91,56 (-0,15) | 6 929 · 95,77 / 91,80 (+0,10) |
| parfaits-50 | 6 966 · 96,07 / 91,76 | 6 980 · 96,14 / 92,44 (+0,68) | 6 992 · 96,17 / 92,50 (+0,74) |
| parfaits-90 | 6 977 · 99,53 / 96,76 | 6 990 · 99,53 / 96,90 (+0,14) | 7 003 · 99,50 / 96,78 (+0,02) |

- **À 12 fils, 20 a un bilan mitigé.** Heart gagne (+1,21 et +2,16). inter-10 perd 0,96 sur les pires images, inter-90 0,44, forrest-10 0,56. Les deux passes de l'actuel ne diffèrent que de 0,04 sur inter-10 : la perte est réelle.
- **15 n'y gagne presque plus sur heart-50** : +0,31, dans le bruit (passes à 87,67 et 86,93 ; l'actuel à 86,61 et 87,36). Il perd 0,39 sur forrest-90 (93,10 et 93,16 contre 93,62 et 93,41).
- **Les pertes de 20 sont dans la première seconde.** Avec plus d'avance, x264 garde plus de réserve au départ : 3,8 Mb/s au lieu de 4,7 la première demi-seconde d'inter-10. Les images 5 à 15 tombent de 95,5 à 94.
- Elles dépendent des fils et du plafond. Sur le portable, inter-10 à 3,5 Mb/s, avec 20 : 4 fils +0,12 ; 6 fils −0,48 ; 8 fils −0,80 ; 12 fils −0,85 à −1,06. forrest-10 : 4 fils +1,06 ; 6 fils +0,38 ; 8 fils −0,09 ; 12 fils −0,52. Au N100, Interstellar a son vrai plafond (5,43 Mb/s) : aucune perte.
- `vbv-init=1` avec 20, à 12 fils : inter-10 94,70, forrest-10 94,00, heart-50 88,67. Les pertes diminuent sans disparaître.
- Partout, nous restons au-dessus de Jellyfin (tableau « Face à l'encodage de Jellyfin ») : de 3,3 points au moins sur les pires images (heart-50).

**Le coût, au N100** (chaîne processeur du serveur sur 30 s de Heart 4K : décodage, `zscale` vers 1080p, x264 à 4 fils, sortie nulle ; puis le temps jusqu'au premier segment HLS de 1 s). 10, 15 et 20 en alternance, quatre passes, la première écartée, médiane des trois autres. Avant chaque passe, aucun autre processus ne tournait (vérifié ; les bancs d'autres agents attendaient). 14 h 23 à 14 h 29.

| | Durée | Processeur (user) | Premier segment |
|---|---|---|---|
| `rc-lookahead=10` (avant) | 25,02 s | 97,15 s | 1 686 ms |
| `rc-lookahead=15` | 25,07 s (+0,2 %) | 97,09 s | 1 886 ms (+0,20 s) |
| `rc-lookahead=20` | 25,27 s (+1,0 %) | 97,32 s (+0,2 %) | 2 083 ms (+0,40 s) |

- Le premier segment arrive plus tard : x264 attend 5 ou 10 images de plus avant de rendre la première. Au N100, la chaîne tourne à 29 images/s environ : 10 images font 0,35 s.
- Une première série (10, 20, 30) avait donné les mêmes écarts : 24,90, 25,15 et 25,37 s ; 1 671, 2 044 et 2 310 ms.

**Retenu : `rc-lookahead=20`** dans `x264Settings[0]` (2026-11-30). La règle de l'utilisateur : 15 si il ne perd nulle part et garde un net gain sur heart-50, sinon 20. 15 ne perd presque nulle part, mais son gain sur heart-50 disparaît à 12 fils (+0,31) et il perd 0,39 sur forrest-90 à 12 fils. 20 règle heart-50 (+5,6 au N100, +2,2 à 12 fils). Ses prix : 0,4 s de plus avant le premier segment au N100, 1 % de temps, et jusqu'à 1 point sur la première seconde d'une scène à bas plafond avec 6 fils ou plus. Les réglages rapides (`Faster`) gardent l'avance de `veryfast`.

### Décodage HEVC sur le processeur : prédiction pondérée et blocs préchargés (2026-11-30)

Le décodage HEVC fait 70 à 87 % du temps d'une conversion sur le processeur seul. Deux correctifs le raccourcissent : `patches/0040` et `patches/0041`. Aucun ne change une image : les `framemd5` sont identiques.

**Profil.** `perf`, Forrest 4K HDR10, 6 fils, portable. Avant : la compensation de mouvement fait 55 % du décodage. Un tiers de ce temps passe dans la prédiction pondérée (`put_uni_w`, `put_bi_w`), en SSE4, en deux passes, 8 pixels à la fois. Le reste : filtre de blocs 9 % (`v_loop_filter_luma` en AVX, sans AVX2), SAO 4 % (surtout la copie du bloc), calcul des bords 6 %, CABAC et résidus 4 %, noyau et libc 7 %. Les fonctions AVX2 de FFmpeg 9.1 couvrent déjà la compensation non pondérée de 16 à 64 pixels.

**0040 : poids par défaut sans pondération.** x265 (`weightp`, actif par défaut) annonce la prédiction pondérée dans le PPS. Mais dans nos films, chaque tranche envoie les poids par défaut (poids 1 << denom, décalage 0). Dans ce cas, le calcul pondéré donne exactement le même nombre que le calcul simple : (v·2^d + 2^(d+k−1)) >> (d+k) = (v + 2^(k−1)) >> k. FFmpeg prenait pourtant le chemin pondéré. Le correctif prend le chemin simple : AVX2, une seule passe. Forrest, Interstellar et Heart sont concernés ; L'Odyssée HDR10 n'annonce pas de pondération.

**0041 : blocs de référence préchargés.** En 4K 10 bits, une ligne d'image fait 7 680 octets : chaque ligne d'un bloc de référence est dans sa propre page. Les préchargeurs du processeur ne suivent pas. Le décodeur attendait donc la mémoire à chaque ligne : le nombre d'instructions baissait de 34 % avec 0040, mais les cycles de 3 % seulement. Le correctif demande toutes les lignes du bloc (luma puis chroma, filtres compris) avant l'interpolation. Précharger aussi le bloc de destination a été essayé : plus lent sur le N100 (+6 %) et sur Zetta (+6 %), écarté.

**Conditions.** FFmpeg 9.1 réduit au décodeur HEVC, compilé par gcc 15 sur le portable avec les options de durcissement de `build.sh` (statique pour Zetta). « Avant » est 9.1 sans correctif HEVC, « après » 9.1 + 0040 + 0041. Décodage seul, `-f null`. Passes alternées, la première jetée, médiane de 5. Une passe est rejetée si d'autres processus ont pris du processeur pendant elle (bancs d'autres agents ce jour-là). Fils du décodeur : ceux du serveur (`decodeThreads`, la moitié des fils logiques, 2 à 6).

**N100** (4 cœurs, AVX2), 30 s :

| Film | Fils | Avant | Après | Processeur avant → après |
|---|---|---|---|---|
| Forrest | 2 (serveur) | 11,61 s | **9,46 s (−18,5 %)** | 22,2 → 17,7 s (−20 %) |
| Interstellar | 2 (serveur) | 12,74 s | **10,32 s (−19 %)** | 25,0 → 20,1 s (−20 %) |
| Forrest | 4 | 7,95 s | 6,87 s (−14 %) | 26,8 → 21,6 s |
| Interstellar | 4 | 8,37 s | 7,44 s (−11 %) | 29,9 → 25,8 s |

10 s, 2 fils : Heart (8 bits) 5,67 → 5,37 s (−5 %, tout par 0040) ; L'Odyssée HDR10 6,57 → 6,38 s (−3 %, tout par 0041). En 1080p (extraits encodés par x265 pour l'essai), 10 bits −7 %, 8 bits −6,5 %.

**Zetta** (i5 M480, SSE4.2 sans AVX, 2 fils comme le serveur), 10 s : Forrest 8,19 → **6,98 s (−15 %)**, Interstellar 9,17 → **7,93 s (−13,5 %)**. Le processeur baisse d'autant. Sur Zetta, 0040 seul ne gagne que 1 à 2 % : sans AVX2, les deux chemins sont en SSE4. Le gain vient de 0041.

**Portable** (Ryzen 5 5600H, AVX2) :

| Film | 1 fil, 8 s : avant → après | 6 fils (serveur), 30 s : avant → après |
|---|---|---|
| Forrest | 3,72 → 3,36 s (−10 %) | 6,28 → 6,22 s (au bruit près) |
| Interstellar | 4,23 → 3,97 s (−6 %) | 7,08 → 6,89 s (−3 %) |
| L'Odyssée HDR10 | 7,67 → 7,55 s (−1,6 %) | 7,30 → 7,27 s |
| Heart (8 bits) | 6,91 → 6,71 s (−3 %) | 5,62 → 5,72 s (+2 %) |

Sur le portable, à 6 fils, le gain disparaît : son cache de 16 Mio et ses préchargeurs font déjà le travail. Sur Heart, 0041 coûte 1,6 % (0040 y gagne 4 %).

**Construction de production** (`deploy/package/ffmpeg.sh`, Debian 12, gcc 12 ; HEAD contre HEAD + 0040 + 0041, cache `1ed6502b13bc3092`). Portable, même méthode :

| Film | 1 fil, 8 s | 6 fils (serveur), 30 s |
|---|---|---|
| Forrest | 3,68 → **3,30 s (−10 %)** | 6,23 → **6,00 s (−4 %)**, processeur 26,9 → 25,9 s |
| Interstellar | 4,19 → **3,90 s (−7 %)** | 6,94 → 6,90 s, processeur 38,3 → 37,8 s |

N100, Forrest, 2 fils (serveur), 30 s : 11,71 → **9,56 s (−18 %)**, processeur 22,3 → 17,8 s (−20 %). Interstellar n'a pas été refait avec ces constructions (N100 pris par d'autres bancs).

**Exactitude.** `framemd5` identiques avant et après : les 5 films (Forrest, Interstellar, L'Odyssée HDR10 et DV, Heart), à 1 fil, 2 ou 6 fils par images, 4 fils par tranches, 12 fils images+tranches ; 6 flux x265 faits pour l'essai, en 8 et 10 bits, dont une taille impaire, avec de vrais poids (22 à 42 tranches à poids non nuls) ; sur le portable (AVX2), le N100 (44 comparaisons) et Zetta (SSE4). Les deux constructions de production donnent aussi les mêmes `framemd5` sur les 4 films, 6 fils, 30 s. Aucune fonction assembleur n'est touchée : checkasm n'a rien de nouveau à vérifier.

**Les fils du décodeur, piste pour le serveur.** Tous nos films sauf L'Odyssée HDR10 sont encodés en WPP (`entropy_coding_sync`). FFmpeg peut alors décoder les lignes d'une même image en parallèle (`-thread_type slice`) au lieu d'images entières. Les fils partagent la même image, donc le même cache. Mesuré avec 0040 + 0041, 30 s :

| Machine, film | Images ×N (serveur) | Tranches ×N |
|---|---|---|
| Portable, Forrest, 6 fils | 5,80 s · 24,6 s proc. | **4,87 s (−16 %)** · 24,0 s |
| Portable, Interstellar, 6 fils | 6,31 s · 34,4 s | **5,71 s (−10 %)** · 28,7 s (−17 %) |
| N100, Forrest, 2 fils | 9,46 s · 17,7 s | **8,86 s (−6 %)** · 17,1 s |
| N100, Forrest, 4 fils | 6,86 s · 21,6 s | **6,15 s (−10 %)** · 21,5 s |

Sans WPP (L'Odyssée HDR10), les tranches ne donnent qu'un fil : 26,9 s au lieu de 6,8 s sur le portable. Le serveur devrait donc lire le drapeau dans le PPS (hvcC) avant de choisir. Pas encore fait.

**Reste à faire.** Le filtre de blocs luma 10 bits en AVX2, deux bords de 8 lignes à la fois (environ 2 % attendus). La copie du bloc avant le SAO (environ 1 %). La pondération réelle (fondus) en AVX2 : rare dans nos films. Le choix des fils par WPP côté serveur.

### N100 : premier segment sur le processeur seul, face à Jellyfin et Emby (relevé le 2026-11-30)

Tiré du brut `~/cmp/resultats2.jsonl` (banc du 2026-11-28, section « N100, extraits corrigés » : extraits corrigés, `banc_portable.py`, deux passes). Jellyfin 12.4 et Emby 4.10 y convertissent sur le processeur seul (essais `cpu-*`) ; Jellyfin aussi par l'iGPU (`qsv-*`) ; ProtoFlix par l'iGPU (`direct-*`, sa vraie chaîne sur cette machine). Premier segment, de la demande au premier segment reçu :

| Extrait | ProtoFlix (iGPU) | Jellyfin QSV | Jellyfin processeur | Emby processeur |
|---|---|---|---|---|
| Heart 4K SDR | **0,32 s** | 1,01-1,03 s | 4,38-4,48 s | 2,49-2,61 s |
| Interstellar 4K HDR10 | **0,52-0,57** | 1,50-1,51 | 4,76-4,81 | 2,09-2,10 |
| Forrest 4K HDR10 | **0,47** | 1,20-1,21 | 3,85-3,86 | 1,77-1,80 |
| Parfaits 1080p (son seul) | **0,31-0,32** | 0,69-0,92 | 0,59-0,69 | 0,53-0,86 |

ProtoFlix forcé sur le processeur (x264), Heart seulement : 1,69 s avec `rc-lookahead` 10, 2,08 s avec 20 (section des pires images de heart-50, 63ba5d57). Il reste devant Emby (2,49-2,61 s) et Jellyfin (4,38-4,48 s) sur le processeur. Les chiffres ProtoFlix de ce tableau datent du serveur du 2026-11-28 ; le banc complet de 10:34 donne depuis 0,26 à 0,45 s.

### Pixel 6 : le HEVC 10 bits décodé en NEON (2026-11-30, après-midi)

Travail d'un agent, sur le Pixel en lecture seule pour Jellyfin et `protoflix-test`, personne ne regardait (vérifié avant chaque passe : pas de `progress` dans le journal, pas de `ffmpeg` de `protoflix-media` ni de Jellyfin, pas de série d'un autre agent). Décodage logiciel seul (`-an -sn -dn -f null`), `taskset` par grappe, médiane de 5 passes alternées, le téléphone refroidi sous 55 °C avant **chaque** passe ; une passe pendant laquelle un autre travail a démarré est refaite.

**Le constat.** FFmpeg 9.1 n'a, sur aarch64, aucune compensation de mouvement HEVC en 10 bits : `qpel`/`epel` (put, uni, bi, uni_w, bi_w) restent en C, comme la bande SAO et les prédictions intra. En 8 bits, seule la bi-prédiction pondérée (`bi_w` h, v, hv) reste en C. Et notre construction de production (GCC 12) n'auto-vectorise pas (`-fno-tree-vectorize`, voir l'AAC) : ce C est scalaire dans les programmes livrés. Profil (échantillonneur `perf_event_open` maison, X1 + A76, 4 fils, Interstellar 4K HDR10, FFmpeg 9.1 compilé avec symboles) : la compensation de mouvement 10 bits en C fait **environ 70 %** du temps (`qpel_bi_hv` 7,3 %, `pel_bi_pixels` 6,5 %, `luma_hv` 5,9 %, `epel_bi_hv` 4,9 %, `qpel_bi_h` 4,8 %...), le filtre de boucle NEON 4 %, CABAC 1,2 %. En 8 bits (Heart) : `qpel_bi_w_hv` 4,5 %, `epel_bi_w_hv` 4,0 %, `qpel_bi_w_v`/`_h` 5 %, le reste déjà en assembleur. H.264 1080p (Les Parfaits Arnaques) : couvert (CABAC 21 %, filtre et MC en NEON) ; rien à gagner là.

**`0050-hevc-arm64-mc-10-bits-neon.patch`** : un fichier d'intrinsèques NEON (`libavcodec/aarch64/hevcdsp_mc_neon.c`), branché à la fin de `ff_hevc_dsp_init_aarch64` :
- toutes les fonctions `qpel`/`epel` 10 bits, largeurs 4 à 64 (la largeur 2 reste en C) ; la bi-prédiction pondérée 8 bits (`bi_w` h, v, hv) ; la bande SAO 10 bits (une table de 32 décalages par `tbl`) ; la copie `uni` 10 bits (le C appelle `memcpy` à chaque ligne).
- **même image** : les sommes qui peuvent dépasser 16 bits sont faites en 32 bits, comme le C en `int`. Les prises dont les coefficients font au plus 32 en valeur absolue sont additionnées en 16 bits (32 × 1023 tient ; le débordement intermédiaire s'annule), seules les grosses (58, 40, 17...) passent en 32 bits : deux fois moins de multiplications 32 bits pour la première passe. Le bi sans débordement : `(v + s2 + off) >> k` = `srshr(shadd(v, s2), k - 1)`.
- **preuves** : `checkasm` (hevc_pel 621 tests, hevc_sao, tout checkasm 3859 tests, plusieurs graines, sur le Pixel), et `framemd5` identiques à FFmpeg 9.1 d'origine sur 9 films (Interstellar, Forrest Gump, The Odyssey, Heart en 8 bits, Firefox 1080p 10 bits, Casino Royale, Moana, Avatar DV, Skyfall ; 6 s chacun, 1 et 8 fils) : **18 sur 18**, avec la construction de travail (GCC 14) comme avec celle de `ffmpeg.sh` (GCC 12).

**Mesures**, construction de `ffmpeg.sh` (HEAD + `0050`) face au FFmpeg déployé dans `protoflix-test` (HEAD, même `configure`), Interstellar à 30 min (8 s, 4 s sur les A55), durée / processeur :

| Cœurs | déployé | + `0050` | gain |
|---|---|---|---|
| X1 + A76 (4-7), 4 fils | 7,44 / 25,3 s | **4,46 / 14,4 s** | −40 % / −43 % |
| A55 (0-3), 4 fils | 17,79 / 63,5 s | **10,02 / 33,8 s** | −44 % / −47 % |
| les 8, 8 fils | 7,10 / 39,0 s | **4,18 / 20,5 s** | −41 % / −48 % |
| Heart 8 bits, X1 + A76 | 5,54 / 18,6 s | **4,80 / 16,4 s** | −13 % / −12 % |

Interstellar (24 i/s) passe de 27 à 46 images par seconde sur les 8 cœurs, et de 0,22 à 0,40 fois le temps réel sur les seuls A55. Départ des passes 51-54 °C, fin de passe 54-56 °C sur les A55, 63-69 °C sur les gros cœurs.

**Avec les `0040`/`0041` d'un autre agent** (poids par défaut sans pondération, blocs de référence préchargés ; constructions de travail GCC 14, qui auto-vectorise le C : les écarts sont donc plus petits qu'en production) :

| Interstellar | 9.1 d'origine | `0040`+`0041` | + `0050` |
|---|---|---|---|
| X1 + A76, 4 fils | 4,86 / 15,7 s | 4,98 / 16,1 | **4,56 / 15,2** |
| A55, 4 fils | 11,72 / 41,7 s | 8,48 / 29,5 | **7,18 / 24,3** |
| The Odyssey, X1 + A76 | | 12,78 / 46,6 | **11,73 / 43,2** |
| Heart 8 bits, X1 + A76 | 5,10 / 17,1 | 4,46 / 14,8 | 4,55 / 15,2 |
| X1 seuls (6-7), 2 fils, 6 s | 4,48 / 8,18 | 4,49 / 8,32 | **3,93 / 7,22** |
| A55 seuls, 4 fils, 2e série | 12,18 / 42,1 | 8,62 / 29,6 | **7,24 / 24,3** |

Sur les gros cœurs mélangés, les passes sont bimodales (le planificateur pose les fils sur un X1 ou un A76) : les A55 seuls donnent les écarts les plus sûrs. Sur les A55 (cœurs dans l'ordre), `0040`+`0041` font à eux seuls −29 %, surtout par le préchargement. Un préchargement dans les fonctions (toutes les lignes du bloc avant de filtrer, sans `0040`/`0041`) donne le même résultat que `0041` : 7,30 / 24,7 s sur les A55, 3,80 / 6,94 s sur les X1. Il est retiré de `0050` pour ne pas doubler celui de `0041`.

**Banc des fonctions** (`checkasm --bench`, un X1, largeur 32, face au C de GCC 14 qui est auto-vectorisé ; face au C scalaire de production l'écart est bien plus grand) : `qpel_h` 2,2×, `qpel_v` 2,4×, `qpel_hv` 1,5×, `qpel_bi_h`/`_v` 2,5×, `qpel_bi_hv` 1,7×, `pel_bi_pixels` 3,1×, `epel_bi_hv` (16) 1,8×, `qpel_uni_w_h` 1,7×, `qpel_bi_w_hv` 1,5× ; en 8 bits `qpel_bi_w_hv` 1,2×. La copie `uni` NEON est plus lente que `memcpy` au banc (0,8×) et neutre en décodage (libc + copie : 6,6 % contre 6,5 %).

**Ce qui reste** (profil après `0050` + `0040`/`0041`, Interstellar) : la compensation de mouvement 10 bits fait encore ~45 %, surtout la seconde passe de `hv` (8 prises sur des valeurs de 16 bits, sommées en 32 bits : rien à regrouper) et les copies `pixels`/`bi_pixels`, bornées par la mémoire ; libc 5 %, le filtre de boucle 4-6 %, `ff_hevc_hls_filter` et `deblocking_boundary_strengths` (C, toutes profondeurs) 6-7 %. Pas encore faits : les prédictions intra 10 bits (< 0,5 % ici), la transformée 4×4 DST 10 bits, le `chroma_mc` H.264 10 bits (aucun H.264 10 bits sur le Pixel), la largeur 2. L'assembleur à la main ne donnerait guère plus sur le filtre : le code que GCC tire des intrinsèques est déjà serré (vérifié au désassembleur).

### Les fils du décodeur dans le serveur : WPP (2026-11-30, après-midi)

La piste ci-dessus est en place. À l'analyse, le serveur lit les données du codec de chaque flux HEVC (`ffprobe -show_entries stream=extradata -show_data`, quelques centaines d'octets). Il en tire les PPS et regarde `entropy_coding_sync_enabled_flag`. Si tous les PPS l'ont, le flux est marqué WPP (colonne `media_streams.wpp`, migration 00059). Décodé sur le processeur, il l'est alors par lignes d'une même image (`-thread_type slice`), avec autant de fils qu'avant. Sans WPP, sans données (MPEG-TS) ou décodé par la carte : rien ne change. Les fichiers déjà analysés le sont à nouveau (version d'analyse 6).

**Conditions.** La chaîne du serveur telle que `TestBanc` la construit (`BANC_CPU=1`, 1080p) : décodage, `zscale`, `tonemap_protoflix` au pic de chaque scène, x264 avec ses réglages du jour. Notre FFmpeg de production avec 0040 et 0041. Sortie `-f null` pour la chaîne, HLS fMP4 pour le premier segment (temps jusqu'au premier segment écrit). Images et tranches alternées, première passe jetée, médiane de 5. Une passe est rejetée si d'autres processus ont pris du processeur pendant elle.

**Portable** (Ryzen 5 5600H ; 6 fils de décodage, x264 en 12 fils) :

| Film | Chaîne, 30 s : images → tranches | Processeur | 1er segment au début | 1er segment après un saut (60 s) |
|---|---|---|---|---|
| Forrest | 10,14 → **9,41 s (−7 %)** | 102 → 91 s (−11 %) | 1,35 → **1,17 s (−13 %)** | 1,62 → **1,34 s (−17 %)** |
| Interstellar | 12,93 → **12,14 s (−6 %)** | 134 → 118 s (−12 %) | 1,73 → **1,48 s (−14,5 %)** | 2,06 → **1,84 s (−10,5 %)** |

**N100** (2 fils de décodage, x264 `superfast` en 4 fils, comme le serveur l'y choisit) :

| Film | Chaîne, 30 s | Processeur | 1er segment au début | Après un saut |
|---|---|---|---|---|
| Forrest | 15,40 → 15,82 s (+3 %) | 56,7 → 55,8 s | 1,46 → **1,40 s (−4 %)** | 2,15 → **1,97 s (−8 %)** |
| Interstellar | 19,74 → 19,90 s (+1 %) | 72,6 → 72,4 s | 1,78 → **1,71 s (−4 %)** | 2,30 → **2,22 s (−3 %)** |

- **Sur le portable, tout va plus vite**, avec un huitième de processeur en moins.
- **Sur le N100, le premier segment arrive plus tôt**, mais la chaîne entière va aussi vite à 1 à 3 % près. Avec 2 fils de décodage et x264 à côté, partager une image ne gagne plus rien.
- **Sans WPP, les tranches seraient une erreur** : L'Odyssée HDR10, forcée en tranches sur le portable, prend 29,6 s au lieu de 16,2 s (+82 %), et son premier segment après un saut 10,2 s au lieu de 3,5 s. Le serveur lui garde les images, sur les deux machines.
- **Mêmes images.** Le décodage donne les mêmes images par construction. Vérifié sur la sortie entière : x264 sur 1 fil, sans VBV, 10 s, les 240 paquets sont identiques en tranches et en images, pour les trois films sur le portable, pour Forrest et Interstellar sur le N100.

**Retenu dans le serveur** : les rangées seulement à partir de 4 fils de décodage (portable, gros serveurs). Le N100 et les vieux i5 (2 fils) gardent les images entières, où les rangées coûtent 1 à 3 % de débit, celui qui compte quand la 4K y tient tout juste.

### L'AAC : les fils au rythme de la lecture, et un fil moins cher (2026-11-30, après-midi)

Travail d'un agent. Trois patchs, `0033` à `0035`, et un fichier, `codecs/aacenc_cost_protoflix.c`. Le son sort identique à l'octet.

**Où partait le processeur au rythme de la lecture.** Les fils d'aide de `0028` attendent 15 µs en tournant entre deux lots, puis s'endorment. Une trame en 5.1 lance des dizaines de lots. Au rythme (`-readrate 1.5`), l'encodeur attend chaque trame : à chaque trame, les aides se réveillent, tournent pendant toute la trame, puis se rendorment. `perf` sur le portable, sans rythme : 29 % des échantillons dans `pool_worker`, l'attente active. Le travail utile ne change pas.

**`0033` : les fils seulement quand les trames attendent.** L'encodeur note l'heure de la fin de chaque trame. Une trame part sur les fils si les 3 dernières sont arrivées moins de 1 ms après la fin de la précédente : elles faisaient la queue. Sinon, elle est encodée sur le seul fil de l'encodeur, et les aides dorment. Le serveur garde donc les fils pendant la première minute (lue sans rythme, `-readrate_initial_burst 60`) et s'en passe ensuite. Le fil qui calcule une tâche ne change rien au résultat.

**`0034` : le coût seul d'une bande, en vecteurs.** Les courbes de `nmr` ne demandent que le coût d'une bande, pour chaque facteur d'échelle candidat.
- Livres 7 à 11 (paires non signées, échappement compris), sur x86 : 4 coefficients à la fois en SSE4.1, 8 en AVX2. Mêmes opérations, mêmes opérandes, même ordre que le C. Seule la somme, et son arrêt à `uplim`, va paire par paire, comme en C. Les tables sont lues une à une : les `gather` d'AVX2 étaient plus lents sur le N100. Sur ARM, le NEON de `0031` reste.
- Livres 1 à 6, partout : le C additionnait aussi l'énergie des valeurs quantifiées, une chaîne d'additions que personne ne lit ici. Le nouveau chemin ne fait que le coût.
- Au démarrage, chaque valeur des livres est comparée à `ff_aac_codebook_vectors`. Au moindre écart, le C reste.

**`0035` : le filtre passe-haut du modèle psychoacoustique en vecteurs** (SSE2, NEON), 4 sorties à la fois, chaque voie avec les opérations du C. La construction n'a pas de contraction (`fmadd`) : vérifié dans le code compilé.

**Même son.** Une construction de contrôle compare chaque coût de bande et chaque filtre au C, et s'arrête au premier écart. Aucun écart sur 2,8 à 6,8 millions de bandes par fichier : Heart (E-AC-3 5.1) et Parfaits (AC-3 5.1), 640 et 256 kb/s en 5.1, 128 kb/s en stéréo. Sur le N100 (AVX2), sur Zetta (SSE4.1, sans AVX) et sur le Pixel (NEON). Puis les MD5, 30 s par cas : 5.1 à 640, 384 et 256 kb/s, stéréo à 256, 192 et 128 kb/s, avec 1, 2 fils et automatique.
- **amd64, construction de production** (`ffmpeg.sh`, avec `0033` à `0035`) contre celle de `main` : 144 fichiers sur 144 identiques, sur le portable. Huit sources : Heart, Parfaits, Interstellar, Forrest, deux extraits en WAV 5.1, stéréo à 44,1 kHz, mono.
- **Constructions réduites**, avant contre après : 108 sur 108 sur Zetta (SSE4.1), 144 sur 144 sur le portable (AVX2). Sur le Pixel (NEON), « après » contre le FFmpeg installé : 99 sur 108 ; les 9 autres sont identiques à « avant » (36 sur 36 sur ces deux sources).
- Au rythme aussi, chaque machine donne un seul MD5 pour ses passes, avant comme après, 1 fil comme automatique.
- La construction de production arm64 n'était pas finie à la fin du travail. Sur le Pixel, contre son FFmpeg installé, la construction réduite « avant » diffère déjà sur 9 cas sur 108 (stéréo à 44,1 kHz en 640 et 384 kb/s, mono passé en stéréo à 256 kb/s), exactement comme « après » : c'est la construction réduite, pas les patchs. À refaire avec la construction de production arm64.

**Les mesures.** FFmpeg réduit à l'AAC, statique, construit avec le GCC 12 de Debian 12 comme `ffmpeg.sh` ; sur le portable, les constructions de production elles-mêmes. « Avant » : les patchs de `main`. « Après » : avec `0033` à `0035`. Heart, E-AC-3 5.1 vers AAC 5.1 à 640 kb/s. Processeur : utilisateur + système de toute la commande FFmpeg (décodage compris). Médianes, passes alternées.

Au rythme (`-readrate 1.5`, 60 s de son, 40 s de durée), processeur :

| Machine | Avant, 1 fil | Avant, automatique | Après, 1 fil | Après, automatique |
|---|---|---|---|---|
| Pixel 6 (3 passes, 50 °C au départ, personne ne regardait) | 24,7 s | **37,4 s** | 24,3 s | **24,5 s** |
| Zetta, i5 M 480 (3 passes) | 16,3 s | **25,3 s** | 13,1 s | **13,1 s** |
| N100 (3 passes) | 7,8 s | **13,3 s** | 7,3 s | **7,4 s** |
| Portable, Ryzen 5 5600H, constructions de production (3 passes) | 4,7 s | **7,6 s** | 4,1 s | **4,1 s** |

Sans rythme, 30 s, durée · processeur :

| Machine | Avant, 1 fil | Avant, automatique | Après, 1 fil | Après, automatique |
|---|---|---|---|---|
| Pixel 6, tous les cœurs (5 passes) | 1,66 · 2,44 s | 1,27 · 4,14 s | 1,59 · 2,22 s | 1,29 · 4,18 s |
| Pixel 6, gros cœurs (`taskset -c 4-7`, 5 passes) | 1,61 · 2,06 s | — | 1,55 · 2,07 s | — |
| Zetta, SSE4.1 (5 passes) | 3,32 · 3,68 s | 2,36 · 6,09 s | **2,63 · 2,99 s** | **2,04 · 5,18 s** |
| N100, AVX2 (5 passes) | 1,61 · 1,77 s | 1,13 · 2,88 s | **1,47 · 1,62 s** | 1,07 · 2,71 s |
| Portable, AVX2, constructions de production (5 passes) | 0,98 · 1,08 s | 0,55 · 1,76 s | **0,78 · 0,89 s** | **0,48 · 1,53 s** |

- **Au rythme, les fils automatiques coûtent maintenant ce que coûte un fil** : 35 % de processeur en moins sur le Pixel, 44 % sur le N100, 45 % sur le portable, 48 % sur Zetta. La durée ne bouge pas. Sans les fils, un fil coûte aussi moins (`0034`, `0035`).
- **Sans rythme, la vitesse reste** : les fils servent comme avant (Pixel 1,29 s contre 1,27 s, dans le bruit).
- **Sur un fil, `0034` et `0035`** : 19 % de processeur en moins sur Zetta (SSE4.1), 18 % sur le portable (AVX2), 8 % sur le N100 (AVX2 sur cœurs Gracemont), 4 % de durée sur le Pixel (son NEON avait déjà les paires).
- Le Pixel sur tous ses cœurs est bruité sur un fil : le fil de l'encodeur tombe tantôt sur un A55, tantôt sur un gros cœur. D'où la ligne `taskset -c 4-7`, ce que fait le serveur pour le son seul.

**L'écart avec `libfdk_aac`** (N100, Jellyfin 12.4, même commande, 5 passes) : 0,99 s de durée et 1,14 s de processeur pour 30 s. Nous : 1,47 s et 1,62 s sur un fil, 1,4 fois plus de processeur (1,77 s avant). Notre `nmr` cherche le meilleur facteur d'échelle par un treillis complet, avec une vingtaine de bissections de lambda par canal et par trame, et calcule le coût de chaque candidat. Fraunhofer, lui, estime. Sur le portable (`perf`, un fil, avec les paires en vecteurs) : coût des bandes en paires 21 %, passe avant du treillis 10 %, courbes 7 %, livres 1 à 6 environ 10 %, modèle psychoacoustique 5 %. Le reste de l'écart tient à la méthode, pas au code : on ne le comblera pas sans changer le son.

**À savoir pour la suite :** le seuil de `0033` (1 ms, 3 trames) se règle par `AAC_POOL_IDLE_US` et `AAC_POOL_WAITING_RUN`. Une bibliothèque qui appelle l'encodeur depuis un fil occupé à autre chose entre deux trames passe aussi en ligne : le son ne change pas, seule la vitesse.

**Essayé et écarté :** les `gather` d'AVX2 pour les tables (plus lents sur le N100, 1,63 contre 1,60 s). L'attente active réduite n'a pas été retouchée : elle fait la vitesse sans rythme (README, `0028`).

### N100 : la chaîne Intel sur la carte, profilée (2026-11-30)

Travail d'un agent sur le N100 du collègue, compte `protoflix`, sans root. La commande est celle du serveur (`~/cmp/cmdcap.txt`) : décodage VA-API HEVC 10 bits 4K, `scale_vaapi` en P010, `hwmap` vers Vulkan, `tonemap_protoflix_vulkan=…:vaapi_out=1`, `hwmap` vers VA-API puis QSV, `h264_qsv` basse consommation, HLS fMP4. 30 s par film, FFmpeg de `main` (`~/cmp/ff-main`). Banc `~/cmp/igpu/igpu.py` : n copies lancées ensemble, rondes alternées, machine au repos et boîtier sous 60 °C avant chaque passe, passe refaite si un autre FFmpeg tourne. Mesures :
- **la carte, moteur par moteur**, par les compteurs du pilote (`/proc/<pid>/fdinfo`, `drm-engine-*`) : `perf` est fermé au compte (`perf_event_paranoid` 4) ;
- **la mémoire de la carte**, par la hausse de `Shmem` dans `/proc/meminfo` (les objets i915 y sont ; la somme par client compte deux fois les surfaces partagées) ;
- **le processeur par fil**, par `/proc/<pid>/task`, et des piles prises par gdb (`gsample.py`) ;
- **le premier segment**, à l'apparition de `seg00000.m4s`.

**Où va le temps de la carte**, un spectateur (secondes d'activité pour 30 s de film) :

| | Moteur vidéo (VDBox) | Moteur de rendu |
|---|---|---|
| Forrest : décodage seul | 1,87-1,93 | 0 |
| Forrest : + `scale_vaapi` | 2,01 | 1,43-1,60 |
| Forrest : + nos tons (mesure du pic comprise) | 1,98 | 2,79 |
| Forrest : chaîne complète, `h264_qsv` | **3,69-3,80** | 2,81 |
| Interstellar : décodage seul · complète | 2,74-2,78 · **5,14-5,29** | 0 · 3,70 |
| Heart (SDR) : décodage seul · complète | 1,79-1,80 · **3,53-3,56** | 0 · 0,53-0,58 |

Nos tons coûtent 1,07 s de rendu, la mesure du pic 0,25 s, la réduction 1,4-1,6 s.

**La limite est le moteur vidéo, unique sur le N100 (`vcs0`)** : le décodage HEVC 4K y prend environ la moitié, l'encodeur H.264 basse consommation l'autre. Au nombre de spectateurs que tient le N100, il est occupé à 97-98 % : Forrest à 7 (26,5 s d'activité sur 27,3 s), Interstellar à 5 (26,1 sur 26,7), Heart à 8 (28,4 sur 29,0). Le rendu n'y est qu'à 75 %, la fréquence de la carte reste à 744-750 MHz (pas de freinage), et le temps vidéo par spectateur ne bouge pas de 1 à 7 copies. Le plafond est donc 30 s / temps vidéo d'une copie : 8,0 sur Forrest, 5,8 sur Interstellar, 8,5 sur Heart ; nous tenons 7, 5 et 8. Rien dans la chaîne entre le décodeur et l'encodeur ne peut ajouter un spectateur.

Les réglages de l'encodeur ne changent pas son temps : `-strict -1` (sans conformité HRD) 3,69 s contre 3,69, `-bitrate_limit 0` 3,73 ; `-low_delay_brc 1` est plus lent (6,42 s sur Interstellar) ; `-extbrc 1` échoue. QSV encode de façon déterministe : le même flux au bit près d'un passage à l'autre, ce qui sert de preuve ci-dessous (`framemd5` des paquets).

**Le processeur** (Forrest, son copié, 3,4 s pour 30 s) : 0,7-0,8 s au fil du décodeur, 0,75 s au fil des filtres, et 1,3 s aux fils du runtime QSV (`libmfx-gen`, qui prennent le nom du fil des filtres) : la préparation des commandes de l'encodeur dans le pilote iHD (`vaEndPicture`). Le fil des filtres passe l'essentiel de son temps bloqué dans `vaSyncSurface`, avant chaque passage à Vulkan.

**`scale_vaapi=format=nv12` avant QSV ne copie rien.** Même taille, même format : `scale_vaapi` laisse passer les surfaces (son mode `passthrough`). Il ne servait qu'à donner le format VA-API au lien entre les deux `hwmap` ; `format=vaapi` fait la même chose, flux identique au bit près. La note « une copie sur la carte » de la section QSV plus haut est fausse.

#### Deux périphériques de trop par conversion

`hwmap=derive_device=…` ne reprend jamais un périphérique dérivé avant : il en crée un nouveau (`av_hwdevice_ctx_create_derived` ne cherche que parmi les parents). La commande ouvrait donc :
- **deux périphériques Vulkan** : `-init_hw_device vulkan=vk@va`, que rien n'utilisait, et celui de `hwmap=derive_device=vulkan` ;
- **trois sessions QSV** : `-init_hw_device qsv=qs@va`, inutilisée, celle de `hwmap=derive_device=qsv`, et celle de l'encodeur.

Et le chargeur Vulkan ouvre chaque pilote installé par Ubuntu (AMD, Nouveau, lavapipe et son LLVM, Asahi, VirtIO…) : 30 ms pour ouvrir Vulkan, dont 18 rendues par `VK_LOADER_DRIVERS_SELECT=*intel_icd*` (151 → 133 ms pour un FFmpeg qui ouvre VA-API et Vulkan, médiane de 11). `*intel*`, qui garde hasvk pour les Intel anciens, gagne autant : 206-208 ms contre 212-214 avec `*intel_icd*` et 231-241 sans filtre, sur une machine plus chargée. La mémoire résidente de chaque FFmpeg qui ouvre Vulkan baisse de 63 Mo.

**Changé dans le serveur** (`server/internal/transcoding/ffmpeg`) :
- `vulkan.go`, `vulkanVAAPIDecoderArgs` : plus de `-init_hw_device vulkan=vk@va` ; `-filter_hw_device va`. Le seul Vulkan est celui que `hwmap` dérive, pendant que le décodeur tourne déjà.
- `qsv.go` : `qsvDeviceArgs` retiré (et ses quatre appels dans `vaapi.go` et `vulkan.go`) ; `format=vaapi` au lieu de `scale_vaapi=format=nv12` ; `-async_depth 2`.
- `vadrivers.go` : `useVulkanDriver`, appelé au début de `vaapiOn` : sur une carte Intel (vendeur `0x8086` dans `/sys/class/drm/renderD*/device/vendor`), `VK_LOADER_DRIVERS_SELECT=*intel*` dans l'environnement de FFmpeg (ANV, et hasvk pour les Intel anciens). Les essais du démarrage tournent avec : si Vulkan n'y passe plus, ce sont les chaînes VA-API qui restent.

**`-async_depth 2`** (4 par défaut dans FFmpeg) : le même flux au bit près (1, 2 et 4 comparés), chaque paquet sort deux images plus tôt, et le runtime garde moins de tampons. À 1, la conversion seule ralentit de 1 à 2 % : écarté.

Un spectateur, 5 rondes alternées, médianes (premier segment · durée · processeur · mémoire résidente de FFmpeg · mémoire de la carte) :

| | Avant | Périphériques uniques + pilote Intel seul | + `-async_depth 2` |
|---|---|---|---|
| Forrest 4K HDR10 | 0,321 s · 3,97 s · 3,49 s · 169 Mo · 315 Mo | 0,289 · 3,94 · 3,46 · 105 · 305 | **0,260** · 3,93 · 3,46 · **105** · **299** |
| Interstellar 4K HDR10 | 0,378 s · 5,44 s · 6,83 s · 182 Mo · 354 Mo | **0,321** · 5,39 · 6,85 · **120** · 344 | 0,321 · 5,39 · 6,81 · 120 · 344 |
| Heart 4K SDR | 0,211 s · 3,70 s · 4,49 s · 96 Mo · 214 Mo | 0,198 · 3,68 · 4,53 · 91 · 214 | **0,197** · 3,68 · 4,50 · 91 · **203** |

Au plafond, trois rondes alternées (vitesse de la plus lente · mémoire prise au système au pic) :

| | Avant | Après (les trois changements) |
|---|---|---|
| Forrest, 7 spectateurs | 1,10× · 2 776-2 895 Mo | 1,10× · 2 620-2 667 Mo |
| Interstellar, 5 | 1,11-1,12× · 2 314-2 352 Mo | 1,12× · 2 164-2 197 Mo |
| Heart, 8 | 1,03-1,04× · 2 178-2 250 Mo | 1,04× · 2 052-2 153 Mo |

Même nombre de spectateurs (le moteur vidéo), 30 à 60 ms de moins au premier segment sur les films HDR, 62 à 64 Mo de mémoire résidente de moins par FFmpeg qui ouvre Vulkan, 150 à 250 Mo de moins au système à pleine charge. **Même image** : les paquets encodés (`framemd5`, 10 s) sont identiques au bit près avant et après, sur Forrest et Heart, pour chaque variante (`ff-main`, sans le Vulkan nommé, sans la session QSV, avec `hwmap` sur le Vulkan nommé, `format=vaapi`, `async_depth` 1, 2 et 4).

#### Dans FFmpeg : 0080 et 0081

Écrits, **pas encore construits ni mesurés** : la construction amd64 est restée plus de trois heures dans `apt` puis l'édition des liens de l'iHD, faute de disque dans la machine Docker du PC (d'autres conteneurs y écrivaient 24 Go). Ils ne sont pas dans `patches/`.
- **0080, `-frame_queue_size` (fftools)** : le nombre d'images en attente entre le décodeur et ses filtres, et entre les filtres et l'encodeur, réglable à 1 (2 par défaut). Le décodeur HEVC du N100 tient 9 surfaces 4K P010 (19 à 25 Mo chacune) : 5 pour la DPB, le reste en route vers `scale_vaapi`. On attend une surface de moins, 19 à 25 Mo de carte par spectateur. À mesurer : la mémoire, et que la vitesse d'un spectateur ne baisse pas. Le serveur ne peut passer l'option qu'à notre FFmpeg.
- **0081, `hwcontext_vulkan` (après 0024)** : une surface VA-API déjà importée est reprise du cache sans être exportée de nouveau (`vaExportSurfaceHandle` et la fermeture de ses descripteurs à chaque image). Le fil des filtres ne l'attend plus non plus (`vaSyncSurface`, la moitié des échantillons de ce fil) quand l'import attend lui-même les écritures de VA-API sur la carte (sync file, `DMA_BUF_IOCTL_EXPORT_SYNC_FILE`). À prouver : `framemd5` des images avant l'encodeur et des paquets encodés, seul et à 7 ensemble ; puis le processeur, le premier segment, et le débit à 1 et 7 spectateurs.

**Écartés :**
- **La mesure du pic dans le shader des tons** (une passe et un envoi de moins par image). L'image N prend le pic de l'image N-1 ; mesurée dans le même passage que les tons de N-1, elle oblige à attendre la fin de ces tons avant d'envoyer ceux de N, au lieu d'en avoir deux en vol. Le gain possible est 0,25 s de rendu sur 30 s, sur un moteur qui n'est pas la limite.
- **Toute autre retouche de la chaîne pour plus de spectateurs** : le moteur de rendu n'est pas la limite, et le moteur vidéo ne fait que décoder et encoder.

### Le vectoriseur de GCC 12 dans nos constructions (2026-11-30, soir)

**D'où vient `-fno-tree-vectorize`.** Du `configure` de FFmpeg 9.1, pas de `build.sh` ni du durcissement de `d0e285ba`. Avec GCC < 13, il ajoute `-fno-tree-vectorize` sur toutes les architectures (« historically been buggy ») ; avec GCC 13 et après, il garde le vectoriseur sur x86, arm et aarch64 seulement. `ffmpeg.sh` construit sur Debian 12, donc avec GCC 12.2 : tout le C sans assembleur tourne en scalaire dans nos paquets, arm64 et amd64. `--extra-cflags=-ftree-vectorize` ne suffit pas : ces drapeaux passent avant ceux du `configure`, et le dernier l'emporte.

**L'essai.** Un correctif d'une ligne au `configure` garde le vectoriseur de GCC 12 sur x86 et aarch64, avec `-O3` et le durcissement inchangés. Construit par `ffmpeg.sh` pour arm64, le `ffmpeg` passe de 20,1 à 22,4 Mo : le vectoriseur a bien travaillé. Dans le `config.mak` d'une construction GCC 12 amd64, il n'y a plus de `-fno-tree-vectorize`, et `-O3` reste.

**Au bit près**
- **arm64, sur le Pixel** (ancien et nouveau `ffmpeg.sh`) :
  - `framemd5` de 13 films, 6 s chacun, en 1 et 8 fils (HEVC 10 et 8 bits, H.264, Dolby Vision, 1080p 10 bits) : **26 sur 26 identiques**.
  - 16 sorties de chaînes, toutes identiques : décodage HEVC 10/8 bits et H.264 en 1 et 8 fils ; son décodé ; AAC 5.1 640k et stéréo 192k, en 1 fil et en automatique ; `tonemap_protoflix=dynamic=1` après `zscale` ; `zscale` seul en 10 et 8 bits ; x264 en 1 fil sans VBV avec nos réglages, seul et après les tons.
  - Pas d'AV1 sur le Pixel. dav1d est de toute façon construit à part, par meson.
- **amd64, GCC 12 vectorisé** (image Debian 12 d'une construction `ffmpeg.sh`, hors réseau, 3 cœurs) :
  - **FATE sans échantillons : 3121 tests, tous bons** (565 de filtres, 373 vsynth, 107 lavf, 56 acodec, 30 sws, 102 groupes checkasm).
  - checkasm groupe par groupe : **100 groupes sur 100**, sur le portable (Ryzen 5600H, AVX2) comme sur Zetta (i5 M 480, sans AVX).
- **checkasm arm64 en GCC 12** : pas construit, faute de chaîne GCC 12 arm64 sans téléchargement. Celui de GCC 14, qui vectorise aussi, passait ses 3859 tests (`0050`).

**Un défaut trouvé au passage, dans `0027`.** checkasm lancé d'un seul tenant plante sur les deux machines x86 (SIGSEGV ou `free()` invalide, rc 139/134), alors que chaque groupe passe seul. La cause :
- `tests/checkasm/lpc.c` déclare `LPCContext ctx;` sur la pile sans l'initialiser ;
- le `ff_lpc_init` de `0027` commence par `av_freep(&s->hann_buf)`, et libère donc ce qui traîne sur la pile.

Les codeurs de FFmpeg ont des contextes mis à zéro : la production n'est pas touchée. checkasm l'est, et tout futur appelant avec un contexte sur la pile le serait aussi. Le correctif est à faire dans `0027` : ne pas libérer dans `ff_lpc_init`, ou mettre le contexte à zéro dans checkasm. **Fait le 2026-11-30 au soir** : `ff_lpc_init` met `hann_buf` à NULL au lieu de le libérer, comme FFmpeg fait pour `windowed_buffer` ; `ff_lpc_end` le libère toujours. Les codeurs partent de contextes mis à zéro : leur sortie ne peut pas changer.

**Mesures sur le Pixel.** `ffmpeg.sh` HEAD contre HEAD + vectoriseur, gros cœurs 4-7, médiane de 5 passes alternées, refroidi sous 55 °C avant chaque passe (départ 52-55 °C), personne ne regardait. Durée / processeur :

| Chaîne | sans | avec | écart |
|---|---|---|---|
| Interstellar 4K HDR10 → 720p SDR, tons + x264 (10 s) | 10,74 / 38,4 s | 10,83 / 39,2 | +0,8 % / +1,9 % |
| Les Parfaits 1080p H.264 → 720p x264 (20 s) | 6,63 / 23,5 s | 6,76 / 24,1 | +1,9 % / +2,6 % |
| AAC 5.1 640k (60 s) | 2,46 / 5,11 s | 2,39 / 4,95 | −2,7 % / −3,1 % |

Le décodage seul n'a pas été mesuré : l'utilisateur s'est mis à regarder un film, la série a été arrêtée et n'a pas repris. Ce qui coûte dans nos chaînes est déjà en assembleur, dans des bibliothèques construites à part (x264, zimg, dav1d), ou vectorisé à la main (nos tons, `0050`). Le vectoriseur n'y change donc rien, sauf un peu pour l'AAC.

**amd64 pas mesuré.** Les deux constructions `ffmpeg.sh` amd64 (ancienne et nouvelle) sont mortes à 19:04, après plus d'une heure, avec le démon Docker du poste (« error waiting for container: unexpected EOF »). Le démon ne répondait plus ensuite.

**Décision : pas retenu pour l'instant.** Le correctif est au bit près partout où c'est vérifié. Mais il ne gagne rien sur le Pixel hors de l'AAC (−3 %), et les chaînes x264 sont un peu plus lentes (+1 à +3 %, à la limite du bruit). Il reste prêt, hors du dépôt, à reprendre si amd64 montre un gain.

### La chaîne du processeur, profilée de bout en bout (2026-11-30)

Où va le temps d'une conversion sur le processeur seul, hors du décodeur HEVC (autre chantier : patchs 0040, 0041 et 0050 ; 0042 à 0049 sont des numéros réservés) et de l'encodeur AAC (0021 à 0035 ; 0036 à 0039 réservés) ? La commande exacte du serveur (`ffmpeg.go`), 30 s, sortie HLS fMP4 :
`-threads 6 -filter_threads 2 -i film.mkv -map 0:0 -vf zscale=w=1920:h=…:f=bicubic[,tonemap_protoflix=peak=1000:dynamic=1],format=yuv420p -c:v libx264 -preset veryfast -crf 15 -maxrate 8M -bufsize 16M -threads 12 -force_key_frames … -x264-params log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20`, le son en AAC stéréo (`aresample` + `alimiter`, `-threads:a 1`), `-f hls … -hls_segment_type fmp4`. Scripts : `bench/chaine/` (`run.sh` la commande, `cat.sh` le classement du profil, `q2.sh` la qualité, `qbench.sh` les temps).

**Le profil** (portable Ryzen 5 5600H, `perf record -g` de tout le processus, FFmpeg de développement non dépouillé : GCC 15 du portable, options de durcissement de `build.sh`, seulement les composants de la chaîne). Part des échantillons :

| Étape | Forrest 4K HDR10 → 1080p | Heart 4K SDR → 1080p |
|---|---|---|
| x264 (ses fils, et l'appel `x264_encoder_encode`) | 45,8 % | 46,3 % |
| décodage HEVC | 34,7 % | 42,5 % |
| `tonemap_protoflix` (dont la mesure du pic 0,6 %) | 6,8 % | — |
| `zscale` (zimg) | 4,9 % | 2,7 % |
| son (décodage, filtres, AAC) | 0,6 % | 0,7 % |
| noyau (fils des filtres et d'x264) | 0,7 % | 0,4 % |
| copies `memcpy` hors x264, cadre `ffmpeg` (ordonnanceur, files) | 0,2 % | 0,2 % |
| démultiplexage Matroska, multiplexage HLS fMP4 | 0,04 % | 0,05 % |

- **Le cadre ne coûte rien.** Aucune image n'est copiée entre le décodeur, les filtres et l'encodeur : des références seulement (`av_frame_ref`, files de l'ordonnanceur). `zscale` ne recopie pas les images du décodeur (alignées sur 64 octets, `realign_frame` ne fait rien). La seule copie est celle qu'x264 fait de chaque image dans ses propres tampons (`plane_copy`, `plane_copy_interleave`) : 0,3 à 0,5 %. La lui donner en NV12 n'en retirerait qu'une partie : non poursuivi.
- **Les conversions de format sont déjà en une passe chacune** : le décodeur sort du `yuv420p10`, `zscale` le réduit sans changer de format, nos tons sortent directement le `yuv420p` d'x264 (`format=yuv420p` ne fait rien). Pas de passage en RGB, ni en flottants, ni de 10 bits planaires intermédiaires.
- **Hors décodage et x264, il ne reste que les tons (7 %) et la réduction (3 à 5 %).** Démultiplexage, multiplexage et HLS : négligeables.
- Par étapes (décodage seul, + `zscale`, + tons, sortie `-f null`, 30 s, 3 passes) : Forrest 24,8 s de processeur, +6,9 s, +8,3 s ; Heart 30,0 s, +6,2 s. Sur Zetta (i5 M 480, SSE4.2 sans AVX, 10 s, fils du serveur : 2 et 2) : Forrest 15,5 s, **+6,0 s** pour `zscale`, **+16,8 s** pour les tons, la chaîne complète 75 s : **les tons font 22 % du processeur d'une conversion sur une machine sans AVX2**, contre 7 % sur le Ryzen. Ce sont les deux cibles.

**`swscale` à la place de `zscale` ? Non.** Celui de FFmpeg 9.1 est trois fois moins cher que zimg sur Zetta (2,9 ms de processeur par image 4K contre 11, mesure indicative), mais son image s'éloigne de la référence (spline36 de zimg) sur la chrominance : en 10 bits, U 66,8 dB contre 71,6 ; en 8 bits, 57,2 dB de moyenne contre 59,4. Écarté.

#### 1. `tonemap_protoflix` en SSE4.1, pour les processeurs sans AVX2

Sans AVX2 (Intel avant Haswell, Atom, Celeron et Pentium Silver jusqu'à Gemini Lake : beaucoup de petits serveurs), le filtre prenait son code générique : huit voies dans deux registres SSE chacune, et le gamma lu dans une table de 256 Ko espacée régulièrement (grossière près du noir, et hors du cache de ces processeurs). Ajouté dans `filters/vf_tonemap_protoflix.c` : une version SSE4.1 sur le modèle de NEON, quatre voies d'un registre, choisie à l'exécution quand l'AVX2 manque (`simd=0` garde le générique).

**Le gamma de cette version.** Essayé d'abord : l'arithmétique d'`oetf_avx2` (polynôme, puissances de 2^(1/12) par `pshufb`). Sur Zetta, le filtre n'allait qu'un quart plus vite que le générique : en retirant tour à tour les morceaux (versions de diagnostic, sous charge), le gamma faisait plus de la moitié du temps, les lectures de la table PQ 11 %, la division rien. Retenu : **une table indexée par les bits du nombre lui-même**, son exposant (les 32 octaves sous 1,0) et les 10 premiers bits de sa mantisse, avec une interpolation linéaire sur le reste. 128 Ko, chaque octave aussi finement échantillonnée, près du noir comme près du blanc.

Image, 48 images 1080p de Forrest et d'Interstellar (`dynamic=1`), face aux tons exacts (le code générique avec `pow()` en double pour le gamma ; la table PQ, commune à tous les chemins, inchangée) :

| Chemin | Forrest | Interstellar |
|---|---|---|
| générique (avant, sans AVX2) | 70,99 dB | 65,93 dB |
| AVX2 (inchangé) | 75,09 dB | 75,97 dB |
| SSE4.1, gamma d'`oetf_avx2` (essai) | 75,12 dB | 75,99 dB |
| SSE4.1, gamma par la table interpolée (essai sans interpolation : 72,51 et 73,77 dB) | **97,23 dB** · SSIM 1,000000 | **82,86 dB** · SSIM 0,999995 |

**Les machines sans AVX2 gagnent aussi en exactitude** : leur image est maintenant la plus proche des tons exacts de tous les chemins. AVX2, AVX-512 et générique sont inchangés au bit près (`framemd5` identique à la production) ; la version SSE4.1 donne la même image au bit près avec GCC 12, 14 et 15.

Vitesse, le filtre seul sur un fil (48 images 1080p de Forrest, temps processeur, lecture des images retirée, 5 passes alternées gardées, `bench/chaine/qbench.sh`), GCC 12 comme `build.sh` :

| Machine | générique (avant) | **SSE4.1** | AVX2 |
|---|---|---|---|
| Ryzen 5 5600H, AVX2 coupé (`-cpuflags -avx2-fma3-avx`) | 1,02 s | **0,51 s (−50 %)** | 0,24 s |
| Zetta, i5 M 480 (Westmere), au calme | 1,67 s | **1,32 s (−21 %)** | — |

Sur Westmere, le générique compilé par GCC 12 était déjà bon (le même code par GCC 14 : 3,0 s) : le gain y est d'un cinquième.

**Dans la chaîne entière sur Zetta** (commande du serveur, Forrest 4K HDR10 → 1080p, 10 s, fils du serveur 2 et 2 ; « avant » : le même binaire avec `half=0` et `simd=0`, c'est-à-dire zimg et le générique, identiques au bit près à la production ; 5 passes alternées gardées, au calme) : **20,22 s → 19,59 s (−3,1 %), 72,6 s → 69,8 s de processeur (−3,8 %)**, les deux changements ensemble.

#### 2. `zscale` : la moitié exacte sans zimg (patch 0070)

Quand `zscale` ne fait que diviser la largeur et la hauteur par deux, en 4:2:0 de 8 ou 10 bits, bicubique par défaut, sans rien changer d'autre (le cas 4K → 1080p du serveur), chaque échantillon de sortie a les mêmes huit coefficients. Le patch le fait lui-même : les lignes d'abord (huit lignes d'entrée en une ligne de 16 bits gardant 4 ou 6 bits de fraction), puis les colonnes, en multiplications-additions de paires de 16 bits (`pmaddwd`), deux lignes de sortie à la fois en AVX2, SSE2 ailleurs sur x86 ; les deux lignes nouvelles de chaque sortie sont lues d'avance. Même noyau que zimg (Catmull-Rom, b = 0, c = 1/2 : vérifié, le bicubique par défaut de zimg est celui-là, pas Mitchell), même placement de la chrominance (gauche, centre, haut, bas), mêmes bords (miroir avec répétition du bord : mesuré contre zimg, 72 dB sur les colonnes et lignes du bord contre 61 à 67 pour les autres règles). Tout autre cas (autre rapport, autre filtre, changement d'espace de couleurs, ARM) reste à zimg. `half=0` rend celui de zimg, identique au bit près à la production. AVX2 et SSE2 donnent la même image au bit près, quel que soit le compilateur (GCC 12, 14, 15).

Image, face à une référence plus fine que les deux : spline36 de zimg calculé sur la source passée d'abord en 16 bits (son propre arrondi 64 à 256 fois plus fin). La sortie de `zscale` (24 images 4K) :

| | zimg (avant) | **moitié (0070)** |
|---|---|---|
| Forrest, 10 bits : PSNR moyen · SSIM | 64,59 dB · 0,999845 | **64,94 dB · 0,999868** |
| Heart, 8 bits | 58,2970 dB · 0,998982 | **58,2971 dB · 0,998982** |
| Forrest, face au même bicubique calculé en 16 bits | 70,19 dB | **71,72 dB** |

En 10 bits, zimg arrondit davantage que le patch (le même noyau calculé en 16 bits est 1,5 dB plus près du nôtre). En 8 bits, les deux sont les mêmes à l'arrondi près (73 dB l'un de l'autre). L'image qu'x264 reçoit, après nos tons (`dynamic=1`), face à spline36 en 16 bits suivi des tons exacts : Forrest 45,76 → **45,87 dB**, SSIM 0,997026 → **0,997489** ; Interstellar 46,14 → **46,20 dB**, 0,997462 → **0,997731**. Partout égal ou meilleur.

Vitesse de la réduction seule (cycles par image 4K, `perf`, un fil, Ryzen 5 5600H) : Forrest 10 bits **16,7 → 12,1 Mcycles (−28 %)**, Heart 8 bits **11,6 → 7,7 (−34 %)** ; en SSE2 (AVX2 coupé) 16,1 → 12,9 et 10,8 → 10,6. Sur Zetta (SSE2, GCC 12, au calme), temps processeur pour 24 images 4K, lecture retirée : Forrest 10 bits 0,54 → **0,46 s (−15 %)**, Heart 8 bits 0,44 → **0,32 s (−28 %)**. La réduction reste limitée par la mémoire : huit lignes de 7,7 Ko par ligne de sortie, relues dans le cache de second niveau. Deux lignes de sortie à la fois en SSE2 était plus lent (16 registres seulement).

**Dans la chaîne entière** (commande du serveur, 30 s, même binaire avec `half=0` et `half=1`, 7 passes alternées gardées après une passe à froid, une passe jetée dès que le reste de la machine a pris plus de 2 s de processeur pendant qu'elle tournait, `bench/chaine/qbench.sh`) :

| Portable, Ryzen 5 5600H | zimg | **moitié** |
|---|---|---|
| Forrest 4K HDR10 → 1080p | 10,82 s · 112,4 s de processeur | **10,68 s · 110,2 s (−1,2 % · −1,9 %)** |
| Heart 4K SDR → 1080p | 10,57 s · 112,2 s | **10,48 s · 111,3 s (−0,9 % · −0,9 %)** |

Plus rapide à chacune des 7 passes en HDR, à 6 sur 7 en SDR. Petit, la réduction ne pesant que 3 à 5 % de la chaîne. Une première série, sans la règle des 2 s, ne voyait rien sous le bruit : un autre banc tournait par moments sur le portable (sa charge moyenne servait de garde, et celle-ci comptait nos propres passes : remplacée). Sur Zetta, la chaîne HDR entière gagne 3,1 % avec les deux changements (section 1).

Ces passes ont été faites avec un FFmpeg de développement (GCC 12 de Debian 12, seulement les composants de la chaîne) ; le flux encodé avec `half=0` y est identique au bit près à celui de la production (x264 sur un fil et sans VBV, `bench/chaine/det.sh`, Forrest et Heart, 5 s), preuve que rien d'autre ne change.

#### Ce qui n'a pas été fait, et pourquoi

- **Fusionner la réduction et les tons en un filtre** : l'image 1080p 10 bits entre les deux (4,6 Mo) reste dans le cache de troisième niveau ; à gagner au mieux la moitié des 1,5 % que coûtent son écriture et sa relecture. Non fait.
- **Plus de fils pour les filtres, NV12 vers x264** : déjà réglés (`-filter_threads 2`, 2026-11-29) ; la copie d'x264 pèse 0,3 à 0,5 %.
- **Le serveur** : aucune ligne de `ffmpeg.go` ne change. Le patch 0070 s'applique à la commande actuelle (`zscale=w=…:h=…:f=bicubic`), et la version SSE4.1 des tons se choisit seule.

## Plus de formats lus, et les vieux décodeurs durcis (2026-11-30)

**Le choix du propriétaire :** ProtoFlix est un vrai serveur de médias. Il lit ce qu'une bibliothèque peut contenir, vieux fichiers compris. Les décodeurs anciens ne sont plus retirés : ils sont durcis. Le retrait de d0e285ba est annulé : TAK, Shorten, JPEG-LS et Targa reviennent.

**La méthode :** la liste de `components.sh` est comparée aux 609 décodeurs et 371 démuxeurs de FFmpeg 9.1. On ajoute ce qu'une bibliothèque peut plausiblement contenir, et seulement si FFmpeg le lit seul. Rien de ce qui demande une bibliothèque de plus, ni encodeur, ni protocole, ni périphérique.

### Ajoutés

| Domaine | Démuxeurs | Décodeurs | Fichiers qu'on rencontre |
|---|---|---|---|
| Sans perte, retour | `tak`, `shorten` | `tak`, `shorten` | `.tak`, `.shn` (concerts, échanges de musique) |
| DSD | `iff`, `wsd` | `dst` | `.dff` (DSDIFF, DST compris), `.wsd`. Le scanner liste déjà `.dff`, qui ne se lisait pas |
| Sony, MiniDisc | `oma`, `aea` | `atrac1`, `atrac3al`, `atrac3pal` | `.oma`/`.aa3` (SonicStage), `.aea` (MiniDisc copiés) |
| Son en WAV, TV | `spdif`, `loas` | — | DTS ou AC-3 dans un WAV (« DTS-CD »), AAC LATM nu des chaînes DVB |
| Enregistrements TV | `wtv`, `ty`, `nuv`, `pva` | `nuv` | Windows Media Center, TiVo, MythTV (RTjpeg), TechnoTrend |
| Vidéosurveillance | `dhav` | — | exports Dahua (H.264/H.265) |
| Web ancien | `nsv`, `ivr`, `vqf` | `rv60`, `twinvq` | Nullsoft Video, RealPlayer (`.ivr`, RealVideo HD), TwinVQ (`.vqf`) |
| Cinématiques | `bink`, `smacker` | `bink`, `binkaudio_dct`, `binkaudio_rdft`, `smacker`, `smackaud` | `.bik`, `.smk` |
| Vieux QuickTime | — | `rpza`, `smc`, `eightbps`, `qdraw`, `mace3`, `mace6`, `qdmc` | MOV des années 1990 |
| Vieux AVI | — | `indeo2`, `truemotion1`, `truemotion2`, `adpcm_ima_dk3`, `adpcm_ima_dk4`, `imc`, `iac`, `truespeech`, `sp5x`, `amv`, `adpcm_ima_amv` | AVI de CD-ROM, d'appareils photo, de baladeurs AMV |
| Captures | — | `fraps`, `lagarith`, `magicyuv`, `tscc`, `tscc2`, `zmbv`, `flashsv`, `flashsv2`, `mss1`, `mss2` | jeux, tutoriels, cours en FLV ou WMV |
| Caméras, montage | — | `cfhd`, `aic`, `v210`, `apv`, `dvaudio` | GoPro CineForm, iMovie, captures 10 bits, APV des Samsung, son DV en MOV |
| Diffusion | — | `dirac`, `cavs` | BBC Dirac en MKV ou TS, AVS chinois en TS |
| Téléphones anciens | `qcp` | `qcelp`, `evrc` | 3GP des téléphones CDMA, mémos vocaux `.qcp` |
| Téléphonie | — | `adpcm_g726le` | G.726 en WAV |
| Sous-titres | `aqtitle`, `mpsub`, `mcc` | — | AQTitle, MPlayer, MacCaption |
| Images, retour | — | `jpegls`, `targa` | |

Au total : 22 démuxeurs et 50 décodeurs de plus, et le retour des quatre décodeurs retirés.

**Le serveur les indexe (d2070fef).** Ces extensions sont ajoutées à `server/internal/scanner/scanner.go` et à `server/internal/catalog/music.go`. Les téléchargements reprennent la liste de la musique : un `.tak`, un `.shn` ou un `.dff` qui arrive est rangé en musique.

### Écartés

| Écartés | Pourquoi |
|---|---|
| musique de tracker (MOD, XM, IT, S3M), sons de consoles (GME) | demandent libopenmpt ou libgme |
| livres audio Audible (`aa`, `aax`) | protégés : il faut la clé du compte |
| menus de DVD (`dvdvideo`), DASH | demandent libdvdnav/libdvdread ou libxml2. Les VOB se lisent déjà (`mpegps`) |
| AVS2, AVS3, EVC, LC3, Codec2, télétexte, ARIB | bibliothèques externes |
| AC-4 | un démuxeur, pas de décodeur dans FFmpeg 9.1 |
| OptimFROG, LA | pas de décodeur dans FFmpeg |
| RKA, OSQ, WavArc, Bonk, A-pac, HCOM | compresseurs d'essai ou d'archive, introuvables en médiathèque |
| jeux et consoles : VQA, RoQ, Interplay, Sega FILM, PSX STR, THP, XMV, HNM, CRI, ADX, BRSTM, ATRAC9, XMA, VMD et environ 150 autres | fichiers de jeux, pas des films. Bink et Smacker sont gardés : ce sont les seuls qui circulent comme vidéos (cinématiques) |
| vieux ordinateurs et dessins : ANSI, ILBM, 8SVX, FLIC, CDXL, PCX, SGI, Sun, XBM, XPM, PhotoCD, PSD, QOI, DDS, EXR, HDR, DPX | images ou animations, pas des médias de bibliothèque. Les pochettes sont en JPEG, PNG ou WebP |
| studio et diffusion : Dolby E (`s337m`), GXF, LXF, R3D, MLV, Cine, HAP, NotchLC, ProRes RAW, Canopus HQ, HQX et Lossless, SheerVideo, AVRP, AVUI, Y41P, R210, R10K | fichiers de montage ou de caméras de cinéma. CineForm et v210 sont gardés : ce sont les seuls qu'on croise hors d'un studio |
| téléphonie et radio : iLBC, SBC, aptX, Siren, G.728, DFPWM, DSS | flux d'appels ou de Bluetooth, pas des fichiers de bibliothèque |
| captures rares : VMware, Cisco, Citrix G2M, Screenpresso, RSCC, FIC, MTS2, Dxtory, MSA1, MSCC | très rares. Fraps, TechSmith, Lagarith, MagicYUV, ZMBV et Windows Media Screen sont gardés |
| VP4, VP7, KMVC, CYUV, ULTI, CLJR, VCR1, WNV1, XL, LOCO, AASC, LCL | codecs d'AVI des années 1990 sans usage connu en film. À ajouter sur un fichier réel |
| démuxeurs bruts (H.261, H.263, Dirac, DNxHD, CAVS, APV, IAMF, PCM nus, images à l'unité) | un flux nu ne se trouve pas en bibliothèque. Les codecs se lisent dans leurs conteneurs |
| SWF, Vivo, MTV | Flash et vieux baladeurs. L'AMV passe par le démuxeur AVI |
| WebP animé, APNG en fichier | des images animées, pas des vidéos |

### Le fuzzing des décodeurs anciens

**Le banc :** `fuzz/decoders.sh` construit les harnais de FFmpeg (`tools/target_dec_fuzzer.c` et `tools/target_dem_fuzzer.c`). Il prend nos sources : FFmpeg 9.1 avec nos patchs et nos codecs. La compilation se fait avec clang 14, libFuzzer, AddressSanitizer et UndefinedBehaviorSanitizer, dans un conteneur Debian 12 limité à 2 cœurs. On obtient un programme par cible : 71 décodeurs et 22 démuxeurs.

```
sh fuzz/decoders.sh build ffmpeg-9.1.tar.xz /tmp/fz 2   # clang, libclang-rt-14-dev, lld, nasm, zlib1g-dev
sh fuzz/decoders.sh seeds /tmp/fz
sh fuzz/decoders.sh run /tmp/fz 180 4 [cibles]          # secondes par cible, cibles en parallèle
sh fuzz/decoders.sh replay /tmp/fz dec_shorten crash-…
```

**Les graines :**
- là où FFmpeg a un encodeur, un petit fichier valide, écrit par un FFmpeg de la même source sans sanitiseurs. `fuzz/seed_dec.c` le met au format du harnais : paquets, extradata, paramètres. C'est le cas de JPEG 2000, JPEG-LS, Targa, TIFF, H.261, G.723.1, G.722, G.726, MagicYUV, CineForm, Flash Screen 1 et 2, ZMBV, RPZA, SMC, Dirac (VC-2), v210, et du DTS/AC-3 en WAV et du WTV ;
- sinon, des paquets vides avec des paramètres sensés (fréquence, canaux, taille de bloc, extradata pour WMA Voice), ou le nombre magique du conteneur.

**Où le banc tourne :** sur Zetta (i5 sans AVX, Debian 13, 4 fils, `nice`). Les programmes y sont copiés depuis le conteneur. Sur le PC de développement, WSL2 a 32 bits d'aléa mmap : l'ASan de clang 14 y plante avant `main`, et `setarch -R` est refusé dans Docker.

**Les durées :** 8 minutes pour chacun des 21 décodeurs que l'audit proposait de retirer, 3 minutes pour chaque nouveau décodeur et démuxeur. Les cibles corrigées ou mal amorcées sont relancées 3 à 8 minutes. Au total, environ 7,6 heures-cœur.

**Les défauts trouvés, corrigés par les patchs 0060 à 0063 :**

| Patch | Cible | Défaut | Gravité |
|---|---|---|---|
| `0060-shorten-frequence-d-echantillonnage-valide` | `shorten` | Fréquence nulle ou négative lue dans l'entête WAVE ou AIFF : chaque trame est refusée par `decode.c` (« invalid frame… This is a bug ») avec `AVERROR_BUG`. Trouvé en quelques secondes, 48 entrées | faible : ni lecture ni écriture hors limites ; le fichier échoue mal |
| `0061-jpeg2000-pas-de-saut-dans-un-flux-vide` | `jpeg2000` | `bytestream2_skip` sur un flux vide de tampon NULL, à la fin des paquets d'une tuile : NULL + 0, comportement indéfini (UBSan) | faible : arithmétique sur NULL, aucun accès |
| `0062-imc-iac-frequence-et-canaux-valides` | `imc`, `iac` | Ni fréquence ni canaux vérifiés : trames invalides et `AVERROR_BUG`, comme Shorten. IAC calcule en plus ses tables à partir de la fréquence. 411 entrées | faible |
| `0063-smacker-table-des-images-dans-le-fichier` | démuxeur `smacker` | Un fichier de 44 octets annonce 16 millions d'images : la table est lue après la fin du fichier, une entrée d'index par image. Plus de 25 s sous ASan, des centaines de Mo | moyenne : déni de service à l'analyse |

**Ce qui est vérifié pour chaque correction :**
- l'entrée minimisée (`-minimize_crash`) échoue avec l'ancien programme et passe avec le nouveau, comme toutes les entrées gardées : 48 pour Shorten, 4 pour JPEG 2000, 411 pour IMC, 2 pour Smacker (0,3 s au lieu de plus de 25 s) ;
- la cible a été relancée : plus rien en 5 à 8 minutes.

Ces défauts se lisent dans le code de 9.1, sans rien télécharger. Les corrections sont les nôtres.

**Le résultat :** aucune erreur mémoire (ASan) ni fuite dans les 93 cibles. Les quatre défauts ci-dessus sont les seuls trouvés.

| Cibles | Couverture finale (arêtes) | Erreurs |
|---|---|---|
| liste de l'audit | `jpeg2000` 26 873, `h261` 14 525, `wmv3image` 12 587, `shorten` 10 820, `atrac3p` 10 806, `jpegls` 10 165, `wmavoice` 9 598, `tiff` 9 496, `mp3adufloat` 8 137, `g723_1` 7 250, `mp3on4float` 7 066, `indeo4` 6 586, `g729` 6 394, `adpcm_g722` 5 380, `gsm_ms` 5 289, `targa` 5 273, `gsm` 5 248, `indeo5` 4 833, `vc1image` 4 209, `adpcm_g726` 3 759, `tak` 3 601 | 0 après 0060 et 0061 |
| 50 nouveaux décodeurs | de `iac` 23 175, `imc` 21 952, `amv` 9 405, `sp5x` 9 263, `cfhd` 8 659, `dirac` 8 291 et `rv60` 8 073 à `mss1` 2 381 et `twinvq` 2 352 | 0 après 0062 |
| 22 nouveaux démuxeurs | de `oma` 13 973, `tak` 9 139, `wsd` 7 501 et `spdif` 7 409 à `iff` 2 251 et `wtv` 1 540 | 0 après 0063 |

**Les limites :**
- 3 à 8 minutes par cible, c'est un premier passage, pas une campagne. OSS-Fuzz fait tourner ces harnais en continu sur l'amont ;
- la couverture reste basse sans bonne graine : `mss1`, `mss2`, `dvaudio`, `qdmc`, `twinvq`, `aic`, `iff`, `wtv`. Il leur faudrait de vrais fichiers ;
- `tak` et la plupart des nouveaux décodeurs n'ont pas d'encodeur : ils partent de rien.

**À relancer** quand on change de version de FFmpeg ou qu'on touche ces patchs. Les corpus obtenus (169 Mo, 3 Mo compressés) ne sont pas dans le dépôt.

### Reste à vérifier

Le paquet n'a pas encore été construit : Docker Desktop est tombé sous la charge des constructions parallèles. Restent donc à mesurer :
- la croissance de `ffmpeg` (24,82 Mo à HEAD) ;
- le décodage des échantillons des nouveaux formats ;
- l'identité des `framemd5` en HEVC, H.264, AAC et AC-3.

TAK, Shorten, ATRAC, DST, QCELP, EVRC, Bink, Smacker, RealVideo HD, Indeo 2, TrueMotion, Fraps, Lagarith, TechSmith et les autres décodeurs sans encodeur ne sont essayés que par le fuzzing, pas sur un vrai fichier.

### N100 : banc complet de fin de journée, face à Jellyfin (2026-11-30, 20:50)

Même banc que celui de 10:34 (« N100 : banc complet avec le petit lanceur ») : `run_head.sh`, `banc_portable.py`, 3 passes par serveur, les 6 extraits, ProtoFlix puis Jellyfin 12.4 en QSV, machine au repos avant. Serveur 042e8700 (chaîne Intel allégée : un seul appareil Vulkan, pilotes Vulkan d'Intel seuls, QSV en `async_depth 2` ; lookahead 20 ; décodage par rangées réservé aux machines à 4 fils de décodage et plus, donc pas ici), FFmpeg amd64 de 8db53b5c construit par `ffmpeg.sh` (AAC 0033-0035, HEVC 0040-0041, tons SSE4.1, 0070). Le serveur avait d'abord fait sa réanalyse unique (00059) sur sa copie des données, arrêtée avant le banc. Résultats bruts : `~/cmp/resultats-head.jsonl` (essais `head-*` et `qsv-head-*`), résumé par `~/cmp/resume_head.py`. Plage sur les 3 passes ; « depuis la demande » est premier + t30.

| Extrait | Premier segment | 30 s depuis la demande | Saut (médiane) | Processeur pendant t30 | Mémoire des programmes |
|---|---|---|---|---|---|
| Heart 4K SDR | **0,27-0,29** · 1,00-1,04 s | **3,73-3,75** · 4,17-4,28 s | **0,26** · 2,94-2,95 s | **4,6-4,7** · 4,6-5,2 s | **61-63** · 156-157 Mo |
| Interstellar 4K HDR10 | **0,39-0,41** · 1,50-1,51 | **5,42-5,45** · 6,34-6,36 | **0,52** · 4,26 | **7,1-7,2** · 8,0-8,6 | **89** · 270-272 |
| Forrest 4K HDR10 | **0,31-0,35** · 1,20-1,31 | **3,94-4,00** · 4,79-4,82 | **0,46-0,47** · 3,46-3,56 | **3,8-3,9** · 4,7-4,8 | **74** · 249-250 |
| L'Odyssée HDR10 IMAX | **0,38-0,40** · 1,40-1,50 | **5,08-5,13** · 5,81-5,88 | **0,88-0,90** · 3,96-3,97 | **4,2-4,4** · 4,8-5,0 | **88-89** · 217-220 |
| L'Odyssée DV 8.1 IMAX | **0,40-0,41** · 1,50-1,51 | **5,29-5,32** · 6,22-6,26 | **0,55-0,56** · 4,26-4,27 | **6,5-6,6** · 6,9-7,5 | **92-93** · 265-271 |
| Parfaits 1080p (son seul) | **0,18-0,20** · 0,69-0,97 | **1,02-1,08** · 1,45-1,87 | **0,23** · 0,73-0,82 | 2,4 · **1,0-1,8** | **13-14** · 15-24 |

(ProtoFlix · Jellyfin QSV.)

- **Devant partout depuis la demande** : 10 à 18 % plus tôt sur les 4K, 26 à 45 % sur le son seul. Le premier segment arrive 3,4 à 4,2 fois plus tôt sur les 4K (jusqu'à 5,4 sur le son seul), les sauts sont 3,2 à 11 fois plus courts, la mémoire 2,4 à 3,4 fois plus basse sur les 4K.
- **Face au banc de 10:34** (même machine, mêmes extraits) : la mémoire des programmes baisse de 9 à 18 % sur les 4K (Forrest 89-92 → 74 Mo, Interstellar 105-109 → 89), le premier segment de 0,03 à 0,08 s sur les 4K HDR (Forrest 0,39-0,40 → 0,31-0,35 s), les sauts de 0,01 à 0,06 s ; Parfaits gagne 0,05 à 0,11 s sur les 30 s. Le reste est dans le bruit : sur le N100 la vidéo passe par la carte, et le débit tient à son moteur vidéo, déjà presque plein (« N100 : la chaîne Intel sur la carte, profilée »).
- **Jellyfin n'a pas bougé** entre les deux bancs (même plage à 0,05 s près) : la machine est la même, l'écart vient de nous.
- Le processeur de Parfaits pendant t30 reste au-dessus de Jellyfin : nous encodons en AAC 5.1, lui en stéréo, et la première minute se lit sans rythme, donc avec les fils de l'AAC (`0033` ne les retire qu'au rythme de la lecture).

### Les nouveaux formats sur la construction officielle, et zlib (2026-11-30, soir)

Construction `ffmpeg.sh` amd64 de d2070fef (codecs de eba7b660), comparée à celle de 8db53b5c, sur le portable (`codecs/check.sh` de l'agent, 1 fil) :
- **Rien ne change pour l'existant** : H.264, HEVC 10 bits, AAC 5.1 et AC-3 décodés au bit près (framemd5 identiques).
- **241 décodeurs au lieu de 191, 103 lecteurs de formats au lieu de 81.** `ffmpeg` passe de 24,9 à 25,9 Mo.
- **16 des 19 échantillons de nouveaux formats se décodent** sans erreur : AC-3 dans du WAV (spdif), CineForm, Dirac, G.722, G.723.1, G.726, H.261, JPEG 2000, JPEG-LS, MagicYUV, RPZA, SMC, Targa, TIFF, v210, WTV.
- **Trois manquaient : Flash Screen Video 1 et 2, et ZMBV.** Ils demandent zlib, et la construction n'en avait pas : le `libssl-dev` de Debian 12 n'amène pas `zlib1g-dev`, et `configure` retire alors en silence tout ce qui en dépend. Cela touchait aussi, depuis toujours, **le PNG et l'APNG** (pochettes et images jointes aux films), TechSmith, les pistes Matroska compressées par zlib et les en-têtes QuickTime compressés. Corrigé dans e2365a7f : `zlib1g-dev` dans `ffmpeg.sh` et le Dockerfile, `--enable-zlib`, et la construction échoue désormais si le PNG manque. `libz.so.1` est une bibliothèque du système, déjà comptée comme telle par `bundle.sh`.
- **Vérifié après la correction** (construction `ffmpeg.sh` de e2365a7f) : les 19 échantillons se décodent, Flash Screen Video, ZMBV et PNG compris ; 247 décodeurs. L'existant reste au bit près (H.264, HEVC 10 bits, AAC 5.1, AC-3 sur le portable ; son AAC 5.1, décodage HEVC et H.264, `zscale` + tons sur le Pixel), et la chaîne 4K HDR → 1080p x264 garde sa vitesse (portable, 4 fils, 8 s : 3,66-3,68 s contre 3,69-3,74 s).

### N100 : les correctifs 0080 et 0081 mesurés (2026-11-30, soir)

FFmpeg de HEAD (e122d048) avec 0080 et 0081, construit sur le portable (`/tmp/pfbuild-igpu`, 30 min), copié sur le N100 en `~/cmp/ff-igpu`, face à `~/cmp/ff-head` (HEAD officiel). La commande est celle du serveur de 042e8700 : un seul Vulkan, pas de session QSV en trop, pilote Vulkan d'Intel seul, `format=vaapi`, `-async_depth 2`. Même banc que plus haut (`~/cmp/igpu/igpu.py`), machine au repos avant chaque passe.

**Même image, au bit près, sur 30 s de Forrest, Interstellar et Heart :**
- les images avant l'encodeur sont identiques (`framemd5`, `ff-head`, `ff-igpu`, `ff-igpu` avec `-frame_queue_size 1`) ;
- les paquets encodés aussi ;
- et encore à plusieurs : 7 Forrest ensemble et 5 Interstellar ensemble donnent chacun le flux d'une conversion seule.

Pour les images, le `hwdownload` se fait depuis Vulkan, sans `vaapi_out` : celui qui suit les surfaces VA-API rendues par notre filtre échoue (« Invalid argument »), sur `ff-head` comme sur `ff-igpu`.

**Un spectateur**, 5 rondes alternées, médianes (premier segment · durée · processeur · mémoire de la carte) :

| | `ff-head` | + 0081 | + 0081 et `-frame_queue_size 1` (0080) |
|---|---|---|---|
| Forrest | 0,264 s · 3,93 s · 3,47 s · 301 Mo | 0,279 · 3,97 · 3,71 · 302 | 0,270 · 3,96 · 3,60 · **276** |
| Interstellar | 0,321 s · 5,39 s · 7,03 s · 345 Mo | 0,328 · 5,49 · 7,47 · 345 | 0,326 · 5,49 · 7,43 · **339** |
| Heart | 0,199 s · 3,68 s · 4,53 s · 204 Mo | 0,198 · 3,69 · 4,57 · 204 | 0,200 · 3,69 · 4,59 · **187** |

**Au plafond**, trois rondes (vitesse de la plus lente · mémoire de la carte de toutes) :

| | `ff-head` | + 0081 | + 0080 |
|---|---|---|---|
| Forrest, 7 | 1,10× · 2 127-2 128 Mo | 1,10× · 2 125-2 135 Mo | 1,10× · **1 947-1 951 Mo** |
| Interstellar, 5 | 1,12× · 1 730-1 734 Mo | 1,11-1,12× · 1 728-1 730 Mo | 1,11-1,12× · **1 692-1 700 Mo** |
| Heart, 8 | 1,04× · 1 625-1 632 Mo | 1,04× · 1 623-1 637 Mo | 1,04× · **1 490-1 493 Mo** |

- **0081 est écarté.** Ne plus réexporter la surface ni l'attendre par `vaSyncSurface` ne gagne rien, et coûte un peu : 0,1 à 0,45 s de processeur en plus pour 30 s, Interstellar 0,1 s plus lent, le premier segment 7 à 15 ms plus tard. Attendre la carte sur le fil des filtres ne coûtait donc rien.
- **0080 est gardé.** Avec une seule image en attente au lieu de deux, chaque conversion économise une surface 4K : 17 à 26 Mo de mémoire de carte, 6 Mo sur Interstellar. Soit 135 à 180 Mo de moins à 7 ou 8 conversions, sans changer la vitesse, l'image ni le premier segment.
- **Le serveur l'utilise sans risque.** Il ne passe `-frame_queue_size 1` qu'aux chaînes VA-API, et seulement si le FFmpeg en place connaît l'option. Ce test se fait au démarrage (`Hardware.FrameQueue1`, essai sur une image de synthèse).

### Décoder sur le processeur quand la carte est pleine (2026-11-30, soir)

**Le mode hybride** existait pour Nvidia, réglé par une variable d'environnement : une fois la carte pleine, une conversion de plus est décodée, réduite et convertie en SDR par le processeur, puis encodée par la carte. Il passe maintenant :
- aux cartes VA-API et QSV ;
- et devient un **réglage d'administrateur, désactivé par défaut**.

**Sur VA-API et QSV, seul le décodage change de place.** L'image décodée est montée sur la carte (`format=nv12|p010le,hwupload`), et la chaîne de la carte continue comme avec son propre décodeur : réduction `scale_vaapi`, nos tons Vulkan, encodeur QSV ou VA-API (`ffmpeg/hybrid.go`). Les chaînes qui décodent par Vulkan (les tons sur AMD) gardent la chaîne du processeur avant l'encodeur, comme chez Nvidia.

**Même flux au bit près que le décodage par la carte**, 30 s, en 2 fils de décodage comme le serveur :
- sur le N100 : paquets identiques sur Forrest, Interstellar et Heart ;
- sur la Vega du portable, Heart en `h264_vaapi` : identiques aussi.

Quand le processeur fait aussi les tons (Nvidia, et le HDR sur AMD), l'image est celle de notre filtre sur le processeur. Interstellar 4K HDR10 → 1080p, 30 s, comparé à la référence sans perte du processeur (`zscale` bicubique et `tonemap_protoflix`, la chaîne même de l'hybride, donc à son avantage) :

| | PSNR Y | SSIM |
|---|---|---|
| RTX, sur la carte | 42,97 dB | 0,9902 |
| RTX, hybride | **43,06 dB** | **0,9905** |
| Vega, sur la carte (Vulkan) | 41,43 dB | 0,9854 |
| Vega, hybride | **42,15 dB** | **0,9866** |

**Le N100 ne gagne pas de spectateur.** Son processeur décode Forrest à 4,35×, Interstellar à 3,95× et Heart à 3,03×, sur 4 fils (3,1 à 3,8 cœurs). Mais pendant que les autres conversions tournent :
- l'hybride prend 1,9 cœur avec Forrest et Heart (2 à 3 sur Interstellar) ;
- et il ralentit le moteur vidéo des autres : 3,77 → 4,3-4,8 s par spectateur sur Forrest, 5,25 → 6,0-6,4 s sur Interstellar.

La mémoire, partagée par le processeur et la carte, est la limite : décodage 4K, conversion de format et montée sur la carte. Avec 4 fils de décodage, vitesse de la plus lente, sur la carte · hybride :

| | Sur la carte seule | Plafond + 1 sur la carte | Plafond + 1 hybride |
|---|---|---|---|
| Forrest (plafond 7) | 1,10-1,11× | 0,97× | 0,91× · 0,90-0,91× |
| Interstellar (plafond 5) | 1,12× | 0,93× | 0,91× · 0,84-0,85× |
| Heart (plafond 8) | 1,04× | 0,92× | 0,96× · 0,96× |

**Comme le serveur l'utiliserait sur le N100** : la carte s'arrête à 5 conversions (`vaapiMaxEncodesLowPower`), la 6e est hybride, en 2 fils de décodage. Mêmes mesures :

| | 5 sur la carte | 6 sur la carte | 5 sur la carte + 1 hybride |
|---|---|---|---|
| Forrest | 1,54× | 1,28× | 1,27× · 1,03-1,04× |
| Heart | 1,66× | 1,38× | 1,47-1,48× · 1,43× |
| Interstellar (4 au lieu de 5) | 1,39-1,40× | 1,11× (5) | 1,17-1,18× · **0,82-0,83×** |

La 6e lecture, refusée aujourd'hui, passe sur Heart et, de justesse, sur Forrest, mais pas sur Interstellar. Une 6e sur la carte ferait aussi bien ou mieux : sur le N100, le vrai levier serait un plafond qui suive le film, pas l'hybride.

**Sur le portable, l'hybride gagne un spectateur** (Ryzen 5 5600H, 12 fils ; commandes du serveur, son copié ; deux rondes alternées) :

| | Plafond sur la carte | + 1 sur la carte | + 1 hybride |
|---|---|---|---|
| Vega (VA-API), Heart 4K SDR | 5 à 1,15-1,20× | 6 à 1,00× | 5 + 1 : **1,11×** (73 à 80 s de processeur) |
| Vega (Vulkan), Interstellar 4K HDR10 | 4 à 1,01-1,04× | — | 4 + 1 : **1,01-1,02×** (110 à 124 s) |
| RTX 3050, Interstellar 4K HDR10 | 5 à 2,6-3,0× | 6 : échec, mémoire de la carte | 5 + 1 : **2,7×** (72 à 76 s) |

Avec un 2e hybride, la RTX échoue (« Cannot allocate memory ») : le maximum, un quart des fils logiques (3 sur ce portable), dépasse sa mémoire. Le Ryzen tient la Vega à 6 + 1 à 0,94× ; 7 sur la carte donnent 0,85×.

**Le réglage.** *Gestion › Serveur › Lecture et conversion*, sous la carte « Conversion vidéo », quand la carte de la machine peut le faire : « Décoder sur le processeur quand la carte est pleine ».
- Désactivé par défaut. Il s'applique aux conversions qui démarrent ; un saut dans une conversion hybride la garde hybride.
- Côté serveur :
  - l'API : `GET`/`PUT /api/v1/admin/server/transcoding` (`hybrid_decode`, `hybrid_available`) ;
  - le choix est enregistré dans les réglages (`transcoding.hybrid_decode`), et remis au démarrage ;
  - `PROTOFLIX_TRANSCODE_HYBRID` ne sert plus que tant que l'administrateur n'a rien choisi.
- Au plus un quart des fils logiques en hybride (1 sur le N100, 3 sur le portable), comme avant.

### Des plafonds qui suivent le film et la mémoire de la carte (2026-11-30, soir)

Dans le serveur, à partir des mesures ci-dessus ; rien de nouveau mesuré sur les machines.

**N100 : la part du moteur vidéo** (`ffmpeg/n100.go`). Le plafond fixe de 5 devient une part par conversion, son temps de moteur vidéo, et le serveur en démarre tant que la somme tient. Le modèle, ajusté sur les trois films (millisecondes de `vcs0` par mégapixel) :
- décodage HEVC 10 bits 0,466 par mégapixel source (Interstellar décodé seul), 8 bits 0,408 (Heart) ;
- encodeur QSV basse consommation 1,72 par mégapixel de sortie (chaîne complète moins le décodage : 1,60 à 1,74), 7 % de plus par l'encodeur VA-API ;
- sortie comptée au moins au quart de la source, comme mesuré (4K → 1080p) : une sortie plus petite ne compte pas moins.

Le modèle donne 3,97 s pour 30 s de Forrest, 5,35 d'Interstellar, 3,70 de Heart (1 à 4 % au-dessus des mesures). Le budget est celui de 8 Heart, 29,7 s pour 30 s. Résultat : **7 Forrest, 5 Interstellar, 8 Heart**, au plus 8 en tout. Ce qui n'a pas été mesuré (autre codec source, HEVC en sortie, HDR gardé, entrelacé, sous-titres incrustés, tons hors de la carte, hybride, source non décrite) compte au moins un cinquième, soit jamais plus qu'avant. Appliqué aux cartes Alder Lake-N et Twin Lake (PCI 0x46D0 à 0x46D4), avec l'encodeur basse consommation ; les autres cartes gardent leur plafond fixe. Le plan transmet maintenant la cadence et la profondeur de la source (`in_frame_rate`, `in_bit_depth`).

**Nvidia : l'hybride borné par la mémoire de la carte** (`ffmpeg/nvidia.go`). Une conversion hybride compte 300 Mio (157 mesurés), à côté des 650 par conversion sur la carte et des 400 de marge : 1 sur la RTX 3050 de 4 Go (au lieu de 3, le quart des fils), 6 sur une carte de 6 Go, 1 si la mémoire est inconnue. Avant chaque hybride, `nvidia-smi` doit aussi rapporter 400 Mio libres. Sinon, la conversion passe entièrement sur le processeur (x264 allégé), dans le même quart des fils, au lieu d'échouer ; un saut l'y garde.

**Le repli sur le processeur dans un dossier disparu** (« chdir … no such file or directory », vu une fois sur le portable). Cause la plus probable, d'après le code : la conversion était arrêtée ou remplacée (Stop, un saut, une autre lecture du compte) pendant que sa carte échouait. Son dossier était en cours de suppression, et le repli partait quand même. Le cas échéant, il aurait laissé tourner un FFmpeg que personne n'arrêtait. Maintenant, le repli vérifie que la session est toujours la sienne avant de recréer le dossier. Une conversion qui démarre pendant qu'on l'arrête s'arrête aussitôt, et l'appel répond `session_stopped` (409) au lieu de 502.

**À vérifier sur les machines :** le N100 à 7 Forrest, 5 Interstellar, 8 Heart en vrai, et des mélanges (4 Forrest + 1 Interstellar + 2 Heart, part 0,96). La cadence réelle de Heart (23,976 supposé : à 25 i/s il n'en passerait que 7). Sur la RTX, 5 + 1 hybride, puis la 7e lecture sur le processeur. Est-ce bien la mémoire qui manque au 2e hybride, et pas la limite de sessions NVENC du pilote, qui répond aussi « out of memory » ?

### Zetta : banc complet sur le processeur seul, face à Jellyfin (2026-11-30, soir)

Zetta : Intel Core i5 M 480 (2 cœurs, 4 fils, SSE4.2, sans AVX), 8 Go, Debian 13 ; la GTX 460M (Fermi) n'a pas de pilote chargé et ne décode de toute façon pas le HEVC. Les deux serveurs convertissent donc sur le processeur seul. ProtoFlix 042e8700 avec le FFmpeg amd64 de 8db53b5c (`ffmpeg.sh`), après sa réanalyse unique. Jellyfin 10.11 et son FFmpeg 8.1.3-Jellyfin copiés du N100 (aucun téléchargement), réglé sur « aucune accélération » avec ses tons activés (bt2390). Son FFmpeg, construit pour la glibc 2.43 du N100, tourne par le chargeur de la glibc du N100 (`jfffwrap.sh`), et Jellyfin avec l'ICU du N100. `banc_portable.py` (sans relevé Nvidia : `BANC_NO_NVIDIA=1`), 3 passes par serveur, les 6 extraits ; résultats bruts `/home/protoflix/cmp/resultats-zetta.jsonl` (essais `zetta-*` et `cpu-zetta-*`). Les relevés de température de cette machine ne sont pas lus par le banc.

**Définitions différentes, à savoir.** Notre serveur chronomètre son encodeur au démarrage (30 Mpx/s ici) et plafonne la sortie à 720p sur cette machine (raisons `output_limited_by_server`, `server_too_slow`) ; Jellyfin choisit la sienne d'après le débit demandé (12 Mb/s), sans regarder la machine. Flux reçus : 4,4 à 5,3 Mb/s chez nous, 2,9 à 5,1 Mb/s chez Jellyfin.

| Extrait | Premier segment | 30 s depuis la demande | Saut (médiane) | Processeur pendant t30 | Mémoire des programmes |
|---|---|---|---|---|---|
| Heart 4K SDR | **2,32-2,42** · 10,79-11,04 s | **43,3-43,6** · 49,7-50,6 s | **3,6-3,8** · 33,1-33,2 s | **120-121** · 150-152 s | **202-206** · 404-414 Mo |
| Interstellar 4K HDR10 | **2,24-2,29** · 12,76-12,87 | **39,5-40,0** · 60,8-61,3 | **4,0** · 37,5-37,7 | **134** · 187-189 | **348-379** · 691-702 |
| Forrest 4K HDR10 | **1,88-1,95** · 10,36-10,48 | **33,5-33,6** · 50,7-50,9 | **4,2-4,5** · 37,1 | **107** · 157 | **293-303** · 560-570 |
| L'Odyssée HDR10 IMAX | **3,14-3,18** · 17,90-17,99 | **60,9-61,3** · 85,8-86,1 | **12,0-12,1** · 22,3-53,2 | **186** · 267 | **295-310** · 575-581 |
| L'Odyssée DV 8.1 IMAX | **3,00-3,02** · 17,79-17,90 | **51,1-51,5** · 78,4 | **6,2-6,4** · 44,5-44,7 | **166** · 238 | **383-394** · 704-712 |
| Parfaits 1080p (son seul) | **0,37-0,38** · 1,07-1,82 | **2,08-2,33** · 2,28-3,25 | 1,23-1,31 · 1,23-1,28 | 4,5-4,7 · **2,0-3,3** | 17-31 · 15-21 |

(ProtoFlix · Jellyfin, processeur seul.)

- **Aucun des deux ne tient la 4K en temps réel ici** : 30 s de film demandent 33 à 61 s chez nous, 50 à 86 s chez Jellyfin. La limite est le décodage HEVC 10 bits (168-171 Mpx/s mesurés au démarrage, quand la 4K à 24 images/s en demande environ 200) : aucune définition de sortie plus basse ne la lève.
- **Malgré tout, nous sommes devant partout sur la 4K** : 30 s de film 12 à 35 % plus tôt (Heart 12-14 %, les autres 29 à 35 %), premier segment 4,5 à 6 fois plus tôt, sauts 6,9 à 9,5 fois plus courts (L'Odyssée HDR10 : 1,8 à 4,4 fois), 20 à 32 % de processeur en moins, et environ deux fois moins de mémoire. Une part vient de notre sortie en 720p, choisie parce que la machine est lente.
- Sur Parfaits (son seul), Jellyfin prend moins de processeur : il encode en stéréo, nous en 5.1. Les 30 s depuis la demande se recouvrent (2,08-2,33 contre 2,28-3,25 s), le premier segment est 2,8 à 4,9 fois plus tôt chez nous.

### « Jamais de pause » : baisser la définition quand la conversion ne suit pas (2026-11-30)

**Le réglage.** Gestion › Serveur, « Quand la conversion ne suit pas » : « Toujours la meilleure qualité » (par défaut) ou « Jamais de pause ». Rien ne change tant que l'administrateur ne le choisit pas. Côté API : champ `when_too_slow` (`best_quality` | `never_pause`) de `GET/PUT /api/v1/admin/server/transcoding`, à côté de `hybrid_decode` ; clé `playback.when_too_slow` de la table `settings`.

**Ce que fait le serveur** (`server/internal/transcoding/keepup.go`) :
- **La mesure.** La vitesse de FFmpeg (`speed=`) est une moyenne depuis le départ, pauses comprises : inutilisable pour décider. Le gestionnaire relève lui-même la position produite à chaque tour de surveillance (5 s) et calcule la vitesse sur les 20 dernières secondes. Les pauses (conversion en avance de 60 s) remettent la mesure à zéro.
- **La décision.** Sous 0,8× après 10 s de mesure, ou sous 0,97× après 20 s. Au-dessus, rien : une lecture qui suit n'est jamais touchée.
- **Elle part du plan.** Le plafond du démarrage (`max_height`, 720p sur Zetta), le réglage x264 plus rapide choisi par la prévision (`faster`) et les raisons `output_limited_by_server` / `server_too_slow` restent tels quels : les tailles plus petites partent de la taille déjà prévue, et leur coût vient de la même prévision (`softwareSpeed`).
- **La taille.** La plus grande des tailles prévues (720p, puis 540p, comptées comme une image 16:9) dont la vitesse prévue dépasse 1,15×. Sans chronométrage du processeur (carte, ou processeur non chronométré) : 35 % du travail ne dépend pas de la taille, le reste suit les pixels. Le réglage x264 ne change pas. Le débit suit la taille (4 Mb/s en 720p, 2 Mb/s en 540p, jamais plus que prévu).
- **Le mur du décodeur.** La baisse n'est prise que si elle doit suivre (prévision ≥ 1×), ou au moins diviser par deux la part du temps passée à attendre (1/v − 1). Sinon la taille est gardée, et le journal le dit une fois.
- **Seulement vers le bas.** Encore en retard après une baisse : un cran de plus s'il en reste un, jamais de remontée. Un saut dans le film garde la taille réduite.
- **La bascule.** La conversion est arrêtée, puis sa playlist relue : ce qu'elle liste est entier (`temp_file`). Une nouvelle conversion repart exactement à la fin du dernier segment entier, avec son propre segment d'initialisation (`init1.mp4`), des numéros de segments qui suivent (`-start_number`) et des temps qui continuent ceux d'avant (`-output_ts_offset`, et `movflags=+frag_discont+negative_cts_offsets` pour que le muxer fMP4 ne les ramène pas à zéro). La playlist servie joint les parties avec `#EXT-X-DISCONTINUITY` et la nouvelle `#EXT-X-MAP`. Le client ne fait rien : ni nouvelle session, ni saut. Le web affiche « Définition réduite (540p) pour éviter les pauses » ; la frise des lectures note « Définition réduite ».

**hls.js 1.7 (light), Chrome du volet de navigation, à la jointure** (mire 1280×720 puis 640×360, 23,976 i/s, x264 à B-frames, AAC ; FFmpeg 9.0.2 de Gyan sur le PC) :
- Temps de la deuxième partie ramenés à zéro, avec discontinuité : un trou de 0,083 s (le décalage de deux images des B-frames) dans le tampon, et **l'image figée 3 s** jusqu'au coup de pouce de hls.js (`bufferStalledError`, `bufferNudgeOnStall`).
- Temps continus, avec ou sans discontinuité : **un seul intervalle tamponné (0 → 20,1 s), aucune attente, aucune image perdue**, le changement de taille au bon instant, `ended` à la fin. Retenu, avec la discontinuité (conseillée par la RFC 8216 quand l'encodage change).

**Essai réel sur Zetta.** Conditions : 2026-11-30, 22:04 → 22:41, Zetta seul (le banc de la session principale venait de finir ; charge 1,3 à 3,4 au départ de chaque passe), i5 M 480 sans AVX, 4 fils, Debian 13, FFmpeg `ff-head` du banc, code de la branche (`TestKeepUpTrial`, `server/internal/transcoding/ffmpeg/keepup_trial_test.go`) : détection et chronométrage du démarrage, `Decide` avec le profil web-chromium, gestionnaire réel. Extraits de 2 min de `banc-films`. Vitesse : film produit par 10 s de temps écoulé. Le lecteur est simulé : il lit la playlist au temps réel, attend où elle s'arrête et repart avec 2 s d'avance (hls.js repart plus tôt, ExoPlayer plus tard : le nombre d'attentes en dépend, leur durée totale moins). Une passe par cas, sauf mention.

| Film, cas | Réglage | Taille | Vitesse avant | Bascule | Vitesse après | Attentes | Temps d'attente |
|---|---|---|---|---|---|---|---|
| Interstellar 4K HDR10, plafond 720p, `superfast` | meilleure qualité | 1280×720 | 0,76 à 0,96× | — | — | 42 | 19,3 s sur 144 s |
| idem | jamais de pause | → 960×540 | 0,79× (prévu 0,90× en 540p) | à 14 s du film, 20 s de lecture | 0,95 à 1,03× | 14 (9 avant 24 s, 5 entre 94 et 114 s) | 8,1 s sur 130 s |
| idem, 2e passe | jamais de pause | → 960×540 | 0,79× | à 14 s | 0,94 à 1,02× | 14 | 8,2 s sur 130 s |
| Forrest 4K HDR10, plafond (1280×534), `superfast` | meilleure qualité | 1280×534 | 0,86 à 1,16× | — | — | 10 | 4,8 s sur 134 s |
| idem | jamais de pause | → 960×400 | 0,71× | à 26 s du film | 1,03 à 1,32× | 2 (dont 5,0 s à la bascule) | 7,0 s sur 136 s |
| L'Odyssée 4K HDR10 IMAX (20 Mb/s), plafond 720p | jamais de pause | 1280×720 gardé | 0,50 à 0,57× | aucune : prévu 0,58× en 540p, le décodeur est le mur | — | 41 | 76,3 s sur 170 s |
| Les Parfaits 1080p H.264, client limité à 6 Mb/s, sans plafond (1916×800, `superfast`) | meilleure qualité | 1916×800 | 1,23 à 1,72× | — | — | 0 | 0 |
| idem | jamais de pause | 1916×800 | 1,23 à 1,72× | aucune | — | 0 | 0 |
| idem, plafond du serveur (1280×534, réglage habituel) | jamais de pause | 1280×534 | 1,22 à 1,45× | aucune | — | 1 (au démarrage) | 0,4 s |
| Les Parfaits 1916×800, machine occupée (un autre spectateur : x264 `superfast` 1080p au temps réel à côté) | meilleure qualité | 1916×800 | 0,77 à 0,94× | — | — | 55 | 23,6 s sur 148 s |
| idem | jamais de pause | → 1280×534 | 0,85× (prévu 1,62× en 720p) | à 20 s du film, 24,5 s de lecture | 1,03 à 1,51× | 6, toutes avant la bascule (dont 1,0 s à la bascule) ; aucune ensuite pendant 100 s | 4,8 s sur 127 s |

**Ce qu'on en tire :**
- **Une lecture qui suit n'est pas touchée** (Les Parfaits, 1,2 à 1,7×) : aucune bascule, avec le réglage ou sans.
- **Le cas utile est celui de l'encodeur** : une machine occupée, ou une prévision trop optimiste. Les Parfaits sur Zetta occupé : 23,6 s d'attente en 2 min deviennent 4,8 s, et plus aucune après la bascule.
- **La 4K HEVC sur Zetta est surtout limitée par le décodeur**, comme l'a vu le banc : le plafond de 720p du démarrage était déjà là. Une marche de plus (540p) aide encore près du temps réel (Interstellar 0,85× → ≈ 0,98×, attentes divisées par 2,4 ; Forrest ≈ 0,9× → 1,1×), et pas quand le décodage seul ne tient pas (L'Odyssée à 20 Mb/s, 0,5× : taille gardée, le journal le dit).
- **La bascule coûte une attente** : 1,0 s pour le H.264, 5,0 s pour Forrest (le décodage 4K HEVC repart de l'image clé avant la coupure, à 0,7×). Sur un extrait de 2 min, Forrest y perd (7,0 s contre 4,8 s) ; sur un film entier, les petites attentes de la taille prévue continuent, plus après la bascule.
- **La prévision du coût des tailles est un peu prudente** en 4K (0,90× prévu en 540p, 0,95 à 1,03× mesuré).

**Pas vérifié :** ExoPlayer/Media3 (TV, téléphone) et Safari ne sont pas essayés à la jointure ; leur prise en charge des discontinuités et des changements d'`EXT-X-MAP` en HLS fMP4 est documentée, pas mesurée ici. La TV et le téléphone ne disent pas encore « Définition réduite » (seul le web l'affiche ; le champ `lowered` est dans la réponse du heartbeat et dans la session). Les cartes (VAAPI, NVENC, QSV, hybride) ne sont pas essayées avec le réglage.

### Le portable : banc complet de fin de journée, face à Jellyfin (2026-11-30, soir)

Ryzen 5 5600H (6 cœurs, 12 fils), RTX 3050 4 Go, Radeon Vega, Ubuntu 26.04 live. ProtoFlix 19f51e9c avec `protoflix-engine` et le FFmpeg amd64 de e2365a7f (`ffmpeg.sh` : HEVC 0040-0041, WPP, AAC 0033-0035, tons SSE4.1, 0070, zlib), après sa réanalyse unique. Jellyfin 12.4 par son paquet. `run_head.sh` puis `run_head_banc.sh` (les chemins comme `run_banc.sh` : cartes cachées par `InaccessiblePaths`), `banc_portable.py`, **2 passes** par serveur et par chemin, les 6 extraits. Bruts : `/opt/pf/resultats-head.jsonl` (essais `head-cpu|rtx|amd-*`). Chaque case est premier + t30 calculé passe par passe, puis la plage.

**À savoir avant de comparer avec la nuit dernière :** la machine est plus lente ce soir pour les deux serveurs (Jellyfin, processeur, Heart : 9,19-9,29 s contre 8,34-8,66 s la nuit dernière ; Interstellar 14,2-14,4 contre 11,9-12,1). Seule la comparaison dans un même banc compte.

| Chemin, extrait | 30 s depuis la demande PF · JF | Premier segment PF · JF | Saut PF · JF | Flux reçu PF · JF |
|---|---|---|---|---|
| Processeur, Parfaits (son seul) | **0,55** · 0,95-1,22 s | **0,11** · 0,46-0,71 s | **0,16** · 0,52-0,61 s | 6,9 · 8,6 Mb/s |
| Processeur, Heart 4K SDR | 10,69-10,96 · **9,19-9,29** | **0,90-0,91** · 2,27-2,29 | **1,00-1,01** · 5,98 | 9,2 · 3,2 |
| Processeur, Interstellar 4K HDR10 | **12,38** · 14,24-14,38 | **1,06-1,11** · 3,49 | **1,39-1,42** · 9,16-9,24 | 6,2 · 3,3 |
| Processeur, Forrest 4K HDR10 | **9,63-9,72** · 11,31-11,37 | **0,85-0,86** · 2,77 | **1,18** · 8,22-8,31 | 4,1 · 2,9 |
| Processeur, L'Odyssée HDR10 | 16,36-16,58 · **16,07-16,27** | **1,43-1,45** · 3,68-3,79 | **2,74-2,75** · 10,55-10,75 | 9,0 · 4,7 |
| Processeur, L'Odyssée DV 8.1 | **14,86-14,99** · 16,21-16,34 | **1,28-1,29** · 4,10 | **1,74-1,79** · 9,91-9,99 | 7,5 · 5,2 |
| RTX, Parfaits | **0,51-0,55** · 1,04-1,26 | **0,11-0,12** · 0,45-0,73 | **0,16** · 0,52-0,61 | 6,9 · 8,6 |
| RTX, Heart | **1,72** · 1,80-1,83 | **0,33** · 0,65-0,67 | **0,42-0,43** · 1,01-1,02 | 13,3 · 13,7 |
| RTX, Interstellar | 2,41 · **2,19-2,21** | **0,44** · 0,75-0,76 | **0,56** · 1,21 | 6,2 · 11,2 |
| RTX, Forrest | 1,94-1,95 · **1,73-1,82** | **0,43** · 0,65-0,66 | **0,54** · 1,12 | 4,1 · 10,0 |
| RTX, L'Odyssée HDR10 | 2,33-2,34 · 2,32-2,43 | **0,43** · 0,85 | **0,79-0,80** · 1,42 | 13,0 · 13,6 |
| RTX, L'Odyssée DV 8.1 | 2,42-2,51 · 2,49-2,50 | **0,44-0,48** · 0,85-0,86 | **0,60** · 1,31 | 7,4 · 10,9 |
| Radeon, Parfaits | **0,55** · 0,95-1,29 | **0,11** · 0,46-0,79 | **0,16** · 0,61 | 6,9 · 8,6 |
| Radeon, Heart · Interstellar · Forrest | 5,70-6,94 · 7,47-7,50 · 5,75-5,76 · erreur 500 | | | |
| Radeon, L'Odyssée HDR10 · DV | 7,32 · 7,43 · erreur 500 | | | |

(Gras : le plus tôt ; égalité à 0,05 s près sans gras.)

- **Sur le processeur, la journée a retourné trois films** : Interstellar 13-14 % plus tôt que Jellyfin (égalité la nuit dernière), Forrest 14-15 % plus tôt (égalité), L’Odyssée Dolby Vision 7 à 9 % plus tôt (6-8 % derrière). L'Odyssée HDR10 passe à égalité (1 à 3 % derrière, contre 6-8 %). **Seul Heart reste derrière**, de 15 à 19 % : nous y envoyons près de trois fois plus de débit (9,2 contre 3,2 Mb/s, CRF 15 plafonné contre son CRF 23), donc une image bien meilleure.
- **Sur le processeur, toujours** : premier segment 2,5 à 3,3 fois plus tôt, sauts 3,8 à 7 fois plus courts, 1,3 à 1,7 fois moins de mémoire. Le processeur est plus bas, sauf sur Heart et L'Odyssée HDR10, où nous encodons deux à trois fois plus de débit.
- **Sur la RTX** : devant sur Heart (4-6 %), à égalité sur les deux L'Odyssée, encore derrière sur Interstellar (9-10 %) et Forrest (7-13 %). Rien d'aujourd'hui ne touchait ce chemin. Sur ces deux films, Jellyfin envoie 1,8 à 2,4 fois plus de débit (NVENC en `p1`, réduction bilinéaire, tons figés : « La RTX à armes égales »). Chez nous, partout : premier segment 1,5 à 2 fois plus tôt, sauts 1,8 à 2,4 fois plus courts.
- **Sur la Radeon, Jellyfin échoue toujours sur les cinq films 4K** (erreur 500 à chaque requête) ; nous les servons en 5,7 à 7,5 s pour 30 s.
- **Le son seul** est prêt 1,7 à 2,3 fois plus tôt, sur les trois chemins.

### La 1.0.0 vérifiée avant publication (2026-11-30, 23:50)

La version 1.0.0 (commit 4a15ece3), construite et signée par `PUBLISH_DRY=1 sh deploy/package/publish.sh 1.0.0`, avec le FFmpeg 594131a7 (cache : amd64 compilé sur le poste, arm64 sur le portable) et les applications TV 0.2.15 et téléphone 0.3.10 déjà publiées. Vérifiée sur trois machines avant l'envoi :

- **Archive amd64** : `protoflix` et `protoflix-engine` annoncent 1.0.0, 4a15ece3 ; FFmpeg à 247 décodeurs (PNG, ZMBV, TAK compris) avec `-frame_queue_size` (0080) ; applications, web et `install.sh` présents. Démarrée sur le portable avec des données vides : répond, détecte la chaîne Nvidia, aucune erreur.
- **Pixel 6, paquet arm64** : serveur, lanceur et web du paquet installés (base déjà à 60) ; le FFmpeg du paquet est identique octet pour octet à celui installé. La chaîne gs101 passe ses essais de démarrage sous l'unité média durcie ; un encodage H.264 matériel par `protoflix-engine media-run` fait 10 s en 720p à 5× le temps réel ; une lecture réelle d'Interstellar (lecture directe sur la TV) suit sa progression sans erreur.
- **Image Docker amd64**, sur le portable, comme `compose.yaml` (sans le socket) : saine en 8 s, 1.0.0, moteurs confinés, `protoflix-engine` utilisé (vu par `bpftrace` : chaque moteur passe par lui), aucune erreur ; deux conversions réelles sur le processeur (Heart 4K, Forrest 4K HDR10) donnent leur premier segment en 0,92-0,95 s depuis la demande.
- **Archive amd64 sur le N100**, une passe de `banc_portable.py` contre le serveur 042e8700 du banc de fin de journée (3 passes) : premier segment, 30 s et sauts dans les mêmes plages, à 1-6 % près au plus (Parfaits, t30 0,89 s contre 0,84-0,88), même processeur et même mémoire. Chaîne Intel : décodage VA-API, tons Vulkan, QSV basse consommation, avec `-frame_queue_size 1`. Aucune erreur, aucun avertissement.

**Non vérifié avant publication** : le plafond par film du N100 en conditions réelles (7 ou 8 conversions ensemble demandent au moins 4 comptes : 2 conversions par compte au plus), l'hybride Nvidia borné par la mémoire, une vraie mise à jour automatique et l'installation du `.deb`.

### N100 : le plafond par film vérifié avec de vrais spectateurs (1.0.0, 2026-12-01)

Archive 1.0.0 linux-amd64 (4a15ece3) telle que publiée, son FFmpeg, sur le N100 (0x46d1, QSV basse consommation, tons par Vulkan), service utilisateur, copie de `pf-data`. 5 comptes adultes, 2 appareils chacun (`MaxConversionsPerAccount = 2`). Chaque spectateur : `POST /playback/sessions` en `web-chromium@1`, H.264 8 bits 1080p, puis les segments à la suite, aussi vite que servis, sur les 60 premières secondes du film ; le spectateur de trop part 15 s après les autres. Vitesse = secondes de film / secondes depuis la requête ; carte ou processeur d'après la commande FFmpeg (`/proc`) ; occupation du moteur vidéo par `drm-engine-video` (`fdinfo`). Boîtier à 43-48 °C au départ, 51-58 °C au plus chaud.

- **Forrest** (part 0,134) : 7 sur la carte à 1,09-1,12× (régime 1,11-1,12×), premier segment 0,8-2,1 s, moteur vidéo occupé à 98,6 % ; le 8e refusé (503 `resources_exhausted`) à la création. Deux passages, mêmes chiffres à 0,01× près.
- **Interstellar** (0,180) : 5 à 1,12-1,15× (régime 1,15×), 0,8-2,1 s, 98,8 % ; le 6e refusé (503).
- **Heart** (0,125) : 8 à 1,01-1,04× (régime 1,03×), 0,7-2,0 s, 98,4 % ; le 9e refusé (503). La marge la plus mince : un boîtier plus chaud pourrait ne pas tenir.
- **Mélange** 4 Forrest + 1 Interstellar + 2 Heart (0,964) : 7 à 1,05-1,09×, 98,6 % ; un Heart de plus (1,089) refusé (503).

Le plafond suit donc le film comme prévu. Aucun repli sur le processeur, aucune taille baissée, et les séances en cours n'ont pas ralenti au refus. Carte pleine par la part : refus net, jamais le processeur (le passage par le processeur ne sert qu'au plafond de 8). Le second appareil d'un même compte a son premier segment environ 1,2 s plus tard : les démarrages d'un compte se suivent (`lockAccount`). Sur le compte `protoflix` du N100, sans « linger », un service utilisateur s'arrête à la fermeture de la dernière session SSH : garder une session ouverte pendant un banc.

### N100 : consommation face à Jellyfin, par les compteurs RAPL (1.0.0, 2026-12-01)

Archive 1.0.0 linux-amd64 (4a15ece3) telle que publiée, son FFmpeg, son ffprobe et son web, service utilisateur sur 127.0.0.1:8097, copie de `pf-data` (migration 51 → 60 au démarrage, serveur au repos en moins d'une minute). Jellyfin 12.4 lancé comme dans `run_head.sh`, puis `mb_mode.py jellyfin qsv` (sans bridage, tons VPP, encodeurs basse consommation). Un seul serveur à la fois. Demande de `banc_portable.py` : `web-chromium@1`, H.264 8 bits, 1080p. Compteurs RAPL ouverts au compte `protoflix` par le propriétaire, jusqu'au prochain redémarrage : `intel-rapl:0` (boîtier, carte intégrée comprise) en chiffre principal, cœurs, uncore et `intel-rapl:1` (psys) relevés aussi, retour à zéro géré. **Ce sont des chiffres de la puce, pas de la prise** : la mémoire, le disque, la carte mère, le ventilateur et l'alimentation n'y sont pas. Avant chaque mesure : boîtier sur 10 s à moins de repos + 0,4 W et température du boîtier (coretemp « Package id 0 ») sous 50 °C ; l'attente n'a jamais dépassé 60 s. Départs à 41-45 °C, pics à 46-63 °C. Deux passes, serveurs alternés (ProtoFlix puis Jellyfin, puis Jellyfin puis ProtoFlix) ; médiane des deux, les passes concordent à 0,03 W près. Le client tourne sur le N100 lui-même. Processeur : `CPUUsageNSec` de l'unité du serveur. Cache de pages vidé avant chaque mesure.

**Repos** (2 min) : 1,71 W de boîtier dans les trois cas (serveurs arrêtés 1,703-1,712 ; ProtoFlix 1,705-1,713 ; Jellyfin 1,705-1,712). Un serveur au repos ne coûte rien de mesurable (ProtoFlix 0,52 s de processeur en 2 min, Jellyfin 0,11-0,12 s).

**Un spectateur au rythme du film** (6 s de film d'avance prises à la suite, puis chaque segment quand l'avance retombe à 6 s ; fenêtre de 120 s depuis la demande ; watts au-dessus du repos du serveur). Les extraits font 121-129 s : la fenêtre contient toute la conversion, ce n'est pas un régime établi.

| Extrait | Boîtier en plus | Processeur sur 120 s | Premier segment |
|---|---|---|---|
| Heart 4K SDR | **+0,50** · +0,63 W | 25,7 · 24,9 s | **0,25** · 1,43 s |
| Forrest 4K HDR10 | **+0,57** · +0,60 | **17,6** · 22,9 | **0,31** · 1,23 |
| Interstellar 4K HDR10 | +0,78 · **+0,68** | 36,5 · 36,1 | **0,37** · 1,50 |
| L'Odyssée HDR10 IMAX | +0,69 · **+0,61** | **19,2** · 22,4 | **0,38** · 1,39 |
| Parfaits 1080p (son seul) | +0,20 · +0,18 | 13,5 · **6,1** | **0,18** · 0,70 |

**Énergie par minute de film** (60 premières secondes aussi vite que servies ; joules de boîtier par minute, entre parenthèses sans le repos, puis la durée) :

| Extrait | ProtoFlix | Jellyfin QSV |
|---|---|---|
| Heart | 43,4 (30,7) J · 7,46 s | **38,5** (25,0) J · 7,89 s |
| Forrest | **40,7** (27,3) · 7,80 | 46,8 (31,9) · 8,73 |
| Interstellar | **62,7** (44,5) · 10,63 | 63,8 (43,9) · 11,71 |
| L'Odyssée | **50,7** (33,9) · 9,84 | 55,9 (37,6) · 10,72 |
| Parfaits | 17,8 (13,1) · 2,80 | **16,2** (12,0) · 2,54 |

**4 spectateurs de Forrest au rythme du film**, 120 s (ProtoFlix : 2 comptes adultes de test, 2 conversions chacun ; Jellyfin : un compte, 4 appareils) : ProtoFlix 3,73 W (+2,03), 67,3 s de processeur (0,56 cœur), premier segment 0,5-1,3 s ; Jellyfin 3,76 W (+2,05), 85,7 s (0,71 cœur), 3,8-3,9 s. Aucune coupure des deux côtés : Jellyfin tient lui aussi les 4 au temps réel.

(ProtoFlix · Jellyfin QSV, en gras le plus sobre ou le plus rapide quand l'écart dépasse le bruit.)

- **Pas de vainqueur net en énergie** : un spectateur coûte 0,2 à 0,8 W de boîtier pour 1,71 W de repos, des deux côtés ; les deux serveurs font travailler la même puce vidéo. Au plus vite, ProtoFlix dépense 9 à 13 % de moins sur Forrest et L'Odyssée, 2 % sur Interstellar, mais 13 % de plus sur Heart et 10 % sur Parfaits (AAC 5.1 contre stéréo). À 4 spectateurs, même puissance, 21 % de processeur en moins et un démarrage 3 à 7 fois plus tôt.
- **Au rythme du film, ProtoFlix coûte un peu plus sur Interstellar et L'Odyssée** (+0,10 et +0,08 W) alors qu'il coûte moins au plus vite. Son uncore y est plus haut (0,218 contre 0,181 W ; 0,232 contre 0,184). Piste non vérifiée : ProtoFlix étale sa conversion sur la fenêtre, alors que Jellyfin, sans bridage, finit en avance et laisse la carte se rendormir.
- **psys ne sert à rien sur cette carte** : 0,233 W au repos, moins que le boîtier, et il baisse sous charge (0,197-0,23 W). L'uncore lit 0,0 W au repos et sur Parfaits. La consommation à la prise demande un wattmètre.

## V2, lot 1 : défauts corrigés, reprises de FFmpeg, banc des bandes (2026-12-01)

Premier lot de `PLAN-V2.md`. Tout a été fait sur Zetta (i5 M 480, SSE4.2 sans AVX, Debian 13, GCC 14), avec des FFmpeg de développement : 9.1, seulement les composants de la chaîne, assembleur compris, mêmes options de durcissement que `build.sh` (`/root/v2/vbuild.sh`). Deux arbres, construits en 5 min 40 chacun :
- `b-head` : les sources de HEAD ;
- `b-pf` : les mêmes, avec ce lot.

### Les défauts de l'étude

**D1, 0015 (sauts précis) : un paquet qui porte aussi un SPS, un PPS ou un VPS est gardé.**
- Avant, un tel paquet était écarté dès que ses tranches n'étaient pas référencées. Une mise à jour de paramètres qu'il portait seul était perdue pour les images d'après le point demandé.
- `fuzz/preroll_fuzz.c` commence maintenant par des réponses connues : H.264 et HEVC, une tranche seule, ou avec un SPS ou un PPS.
  - L'ancien 0015 échoue à quatre de ces cas, le nouveau les passe tous.
  - Puis 6 millions d'entrées fuzzées sous ASan et UBSan, sans erreur.
- Sauts sur les quatre films du banc, à 37 et 601,5 s, 24 images : les mêmes images qu'avant.

**D2, plus de tolérance à l'application des correctifs.**
- `build.sh` et `fuzz/decoders.sh` passent `patch --fuzz=0`.
- Ce changement a trouvé un vrai cas : **depuis 9.1, 0010 (`scale_g2d`) ne s'appliquait que grâce à la tolérance.** Ses trois morceaux (`configure`, `libavfilter/Makefile`, `allfilters.c`) tombaient au bon endroit, mais rien ne le garantissait.
- 0010 est régénéré contre 9.1. Toute la série s'applique maintenant sans tolérance.

**D3, le filtre CUDA n'attend plus la carte à chaque image (`dynamic=1`).**
- La mesure du pic est lue avec une image de retard, comme le fait déjà le filtre Vulkan.
  - Deux histogrammes servent à tour de rôle.
  - La mesure revient dans de la mémoire verrouillée (`cuMemHostAlloc`, présent dans les en-têtes 11.1), et un événement signale son arrivée.
  - Seule la première image attend encore la sienne.
- L'attente de l'événement est bloquante (`CU_EVENT_BLOCKING_SYNC`). Un premier essai sans ce drapeau tournait à vide : la durée était la même, mais il prenait 4,0 s de processeur pour 60 s de 4K, contre 0,6 s avant.
- **Essayé sur la RTX 3050 du portable**, le 2026-12-01. Ubuntu 26.04, pilote 595.84, FFmpeg de développement construit sur place avec la chaîne CUDA seule, face au FFmpeg 9.1 livré.
  - **La même sortie.** Forrest et Interstellar, 240 images 4K à partir de 60 s, `scale_cuda` Lanczos vers 1080p puis `dynamic=1` : les pics des 241 images sont identiques, et le PSNR entre les deux sorties est infini.
  - Pourquoi le décalage d'une image ne change rien ici : d'une image à l'autre d'un même plan, le 99,9e centile tombe dans la même des 1024 cases, et la moyenne sur 20 images l'absorbe.
  - **Une conversion seule** (chaîne du serveur avec `h264_nvenc` en `p4`, 60 s, 4 passes alternées) : la même durée, Forrest 3,98 s contre 3,97, Interstellar 4,20 s des deux côtés. Le même processeur, 0,6 s.
  - **Trois conversions à la fois** (Forrest, Interstellar, L'Odyssée, 60 s chacune, 3 passes) : la même durée, 12,8 s, et un peu moins de processeur, 2,11 à 2,17 s contre 2,16 à 2,29.
  - **Conclusion :** la RTX est limitée par NVDEC, pas par cette attente. D3 ne raccourcit rien ici, mais il retire une attente à chaque image sans rien changer à l'image. Les cartes au décodeur plus rapide en profiteront peut-être ; c'est à mesurer.

**D13, trouvé en essayant D3 : la mesure du pic CUDA s'effondre avec un clang récent.** Le portable (Ubuntu 26.04) compile le PTX avec clang 21, et `tonemap_protoflix_cuda=dynamic=1` y prend **76 s pour 48 images 4K, contre 0,34 s pour le FFmpeg livré**. L'ancien filtre, construit là, est tout aussi lent (0,5 image par seconde).
- La cause : le noyau additionnait les codes par un `atomicAdd` 64 bits, que le compat de FFmpeg définit comme séquentiellement cohérent. Pour `sm_30`, clang 21 en fait une boucle `atom.global.cas.b64` sur une seule adresse, que tous les fils se disputent. En relâché (`__ATOMIC_RELAXED`), la boucle reste.
- La production n'est pas touchée aujourd'hui : elle est construite par le clang de Debian 12. Mais le premier passage à un clang plus récent (Debian 13, ou BUILD-1) l'aurait frappée.
- Le correctif : le noyau ne compte plus que l'histogramme, et la somme des codes est lue dans ses cases sur le processeur, Σ i·hist[i]. C'est le même entier, donc la même moyenne, et le PTX n'a plus de boucle CAS. Avec clang 21 : 0,43 s pour les mêmes 48 images.

**D4, l'AAC à 48 kHz au plus.**
- Un son à 88,2, 96 ou 192 kHz partait tel quel. Or l'AAC de FFmpeg est réglé pour 48 kHz, et à ces fréquences le même débit s'étale sur deux fois plus de trames.
- Le serveur passe maintenant `-ar 48000` au-delà de 48 kHz, en lecture comme en copie hors ligne.
- La fréquence de la source suit la décision de lecture : `in_sample_rate` dans le plan, l'API et le client web.
- Rien n'est rééchantillonné à 44,1 et 48 kHz.

**D5, un Dolby Vision sans VUI n'est un profil 5 que si son RPU le dit.**
- Le critère est `vdr_rpu_profile` à 0, comme le lit `ff_dovi_guess_profile_hevc`.
- Avant, un profil 8 remuxé sans VUI aurait été remis en forme comme un profil 5, avec des couleurs fausses.
- Le même test sert aux filtres CPU, CUDA et Vulkan. Un profil 5 marqué IPT ne change pas.
- Pas d'échantillon de profil 8 sans VUI sous la main : vérifié par lecture du code et à la compilation.

**D6, 0020 avec un premier segment plus long que les suivants : pas un défaut.**
- Le découpage ne coupe que sur une image clé.
- Avec `hls_init_time` 3 et `hls_time` 2, l'ancien 0020 et une version corrigée donnent les mêmes segments : 4,0 s, puis 2,0 s.
- Avec 1 et 2, les segments sont identiques au bit près (1,0, 1,0, puis 2,0 s).
- 0020 reste tel quel.

**D7, plus de décalage à gauche de vecteurs signés** dans le gamma (AVX2, AVX-512, NEON) : il se fait maintenant en non signé.
- Le code machine des chemins vectorisés x86 est **identique** avant et après (`objdump` de `vf_tonemap_protoflix.o`). Les seules différences sont dans `filter_frame`, et viennent de D5.
- Tons sur Forrest et Interstellar, avec `peak=1000`, `dynamic=1`, `simd=0` et `trc=pq:peak=4000` : les mêmes images.

**D8, 0050 (MC HEVC 10 bits NEON) : les mêmes images que x86 sur des tailles impaires.**
- Extraits Main 10 de 1918×1078 et 202×118, encodés par x265 avec images B, prédiction pondérée et partitions asymétriques.
- Décodés par un FFmpeg arm64 (construction croisée, GCC 14) sous `qemu-aarch64 -cpu max`, en 1 et 4 fils : 48 images sur 48 identiques à x86, dans les quatre cas.
- Sous qemu, ASan plante dès `-version`. **L'essai a donc été fait sur le Pixel 6** (Debian 13, même glibc que la construction croisée), le 2026-12-01, avec un FFmpeg arm64 sous ASan et UBSan (`--toolchain=gcc-asan`, `-fsanitize=undefined`), sur les gros cœurs, personne ne regardait. Cinq entrées : les deux extraits 10 bits ci-dessus, un 202×118 en 8 bits (Main, mêmes options d'x265), et 2 s de Forrest (HEVC 10 bits) et de Heart (HEVC 8 bits) en 4K, copiées telles quelles. Toutes en 1 et 4 fils : **aucune erreur d'ASan ni d'UBSan dans le décodeur, et les mêmes images que x86 dans les 10 cas.**

**D9, pas de course entre les fils de l'AAC.**
- 0029 : le tableau `bp` de `nmr_solve` est sur la pile, et chaque fil écrit le `chosen` de son seul canal.
- 0030 : `window_pair` n'écrit que l'état des deux canaux de sa paire, et `pair_decoupled` n'est écrit qu'après la phase des fenêtres.

**D12, le code mort.** `sqrt_c`, `rcp_avx2`, `sqrt_avx2` et la macro `SQRT` sont retirés du filtre de tons : le modèle ne s'en servait pas, et le code machine est identique à zéro ligne près. La table `oetf` reste : le code générique la lit (`simd=0`, ou une architecture sans SIMD), contrairement à ce que disait l'étude.

**D11, la documentation.** Les numéros 0036 à 0039 et 0042 à 0049 n'ont jamais été des correctifs : ce sont des numéros réservés. La phrase qui les citait est corrigée (plus haut), et le « Reste à faire » est mis à jour.

### Reprises de FFmpeg master

Les six commits relevés par l'étude ont été lus et essayés sur 9.1.

| Commit | Sujet | Décision |
|---|---|---|
| `e689cc63f` | IDCT HEVC 16×16 et 32×32 x86 : colonnes nulles sautées | **Repris : `0045`** |
| `738961c65` | Audio copié affamé avec un `-ss` **de sortie** | Écarté : le serveur saute avant l'entrée |
| `8814ef441` | Fragments fMP4 tombés dans l'init de HLS | Écarté : nos `init.mp4` n'ont ni `moof` ni `mdat`, en conversion comme en copie (Tulsa, 12 s, commande du serveur) |
| `201bb8737` | `-color_primaries` et `-color_trc` respectés | Écarté : le serveur ne les passe jamais |
| `4d218e16d` | Transferts CUDA par mémoire verrouillée | Reporté au lot 3 : ne s'applique pas sur 9.1 (`configure`, `hwcontext_cuda.c`), et ne sert que le mode hybride sur Nvidia, à mesurer sur la RTX |
| `d20993326` | Tranches HEVC d'une même image en parallèle | Reporté au lot 3 : dépend de changements de master dans `hevc/filter.c` et `hevcdec.c`, et ne sert qu'aux flux à plusieurs tranches (TV) |

**0045 mesuré.**
- checkasm `hevc_idct` passe en SSE2.
- Les mêmes images sur Forrest, Interstellar et Heart (120 images à partir de 200 s).
- Décodage seul sur Zetta : 240 images 4K à partir de 200 s, 2 fils comme le serveur les donne, 4 passes alternées au calme.

| Film | avant (processeur · durée) | 0045 | écart |
|---|---|---|---|
| Forrest, HEVC 10 bits | 17,57 s · 9,31 s | 17,25 s · 9,11 s | −1,8 % · −2,1 % |
| Heart, HEVC 8 bits | 22,85 s · 11,69 s | 22,39 s · 11,44 s | −2,0 % · −2,1 % |

Les 8 paires de passes vont toutes dans le même sens. FFmpeg annonçait −2 à −3 % de cycles sur un Core Ultra 7.

**Sur l'Intel N100 (AVX2), aucun gain mesurable.**
- Conditions : FFmpeg construits sur le portable (Ubuntu 26.04 comme le N100), seulement le décodage et les tons, avant et avec le lot. Même mesure : 240 images à partir de 60 s, 2 fils, 4 passes alternées, machine au repos.
- Forrest : 8,63 → 8,61 s de processeur. Heart : 12,15 → 12,13 s. C'est dans le bruit.
- checkasm `hevc_idct` y passe en SSE2 et en AVX2 (38 tests).
- 0045 reste : il ne coûte rien, donne les mêmes images, et gagne sur les processeurs sans AVX.

**Le lot au bit près sur le N100**, chemin AVX2 des tons compris :
- les tons sur Forrest et Interstellar, avec `peak=1000`, `peak=1000:dynamic=1`, `dynamic=1:gather=1`, `dynamic=1:simd=0` et `trc=pq:peak=4000` ;
- les sauts et le décodage sur Forrest, Interstellar, Heart, Les Parfaits (H.264) et L'Odyssée en Dolby Vision 8, à 37 et 61,5 s.

20 cas sur 20 sont identiques.

### Le banc des bandes et la référence 4:4:4

Deux nouveaux outils, décrits dans les règles de `PLAN-V2.md`. Le FFmpeg du banc (`bench/build-vmaf.sh`, libvmaf 3.2.1) est construit sur Zetta, dans `/root/v2/banc`.

**`bench/tons-ref.sh` : nos tons face à une référence en flottants et en 4:4:4.**
- La référence passe par zimg, puis `tonemap=hable` de FFmpeg (la même courbe que nous, sur la composante la plus forte), puis `geq` pour x^(1/2,4).
- Contrairement aux « tons exacts », elle ne reprend pas la structure de notre filtre.
- Conditions : la production d'aujourd'hui, `peak=1000` fixe, 24 images 1080p 10 bits réduites par le `zscale` du serveur.

| Scène | PSNR Y · U · V (16 bits) | SSIM Y · U · V |
|---|---|---|
| Forrest 150 s | 58,87 · 59,77 · 58,71 dB | 0,99902 · 0,99924 · 0,99907 |
| Interstellar 50 s | 59,97 · 60,40 · 59,85 dB | 0,99914 · 0,99942 · 0,99936 |
| Interstellar 110 s | 60,02 · 60,82 · 59,59 dB | 0,99911 · 0,99942 · 0,99935 |

- Sur cette échelle, le seul arrondi à 8 bits donne un plancher de 58,96 dB (bruit uniforme de ±½ LSB).
- **En moyenne, sur ces scènes, la structure de notre filtre (chrominance, gamme écrêtée) reste sous le bruit de l'arrondi.** Les 31 à 35 dB face à libplacebo sur Interstellar (plus haut) viennent donc de la courbe, pas de la structure.
- La chrominance reste à juger sur des bords colorés francs (une mire) : ces scènes en ont peu.

**`bench/cambi.sh` : les bandes selon CAMBI.**
- Il donne la moyenne et les pires 5 % des images. 0 veut dire aucune bande ; à 5, elles commencent à se voir.
- Point de départ : nos tons à `dynamic=1`, puis x264 avec les réglages du serveur (veryfast, CRF 15, plafond 8 Mb/s), 24 images 1080p.

| Scène | tons seuls (8 bits) | après x264 |
|---|---|---|
| Forrest 150 s | 0,58 · pires 0,65 | 0,73 · pires 0,89 |
| Interstellar 50 s | 0,45 · pires 0,84 | 0,75 · pires 1,16 |
| Interstellar 110 s | 0,78 · pires 1,63 | **2,47 · pires 4,02** |

Interstellar à 110 s s'approche du seuil visible : c'est sur cette scène que se jugeront le tramage (Q-1) et l'AQ d'x264 (Q-11).

### Côté serveur

**A-1, une analyse ffprobe de moins par film HDR en HEVC.**
- La première image (couleurs, pic) et les données du codec (WPP) d'un même flux sortent d'un seul ffprobe, au lieu de deux.
- Le test du corpus vérifie maintenant que les deux sont lus ensemble sur le HEVC HDR10 : le pic (MaxCLL 1200) et le WPP.

**A-2, toutes les pistes de sous-titres texte d'un fichier en une seule lecture.**
- La première piste demandée lance aussi l'extraction des autres pistes pas encore en cache, 16 au plus : un seul FFmpeg, une sortie WebVTT par piste. Changer de piste ne relit plus le film.
- Si une autre piste échoue, la piste demandée est refaite seule. La piste en échec n'est pas notée comme telle : elle sera essayée quand on la demandera.
- Tests : un vrai MKV à deux pistes (SRT et ASS) en une passe ; le cache avec un extracteur simulé, pour le regroupement et le repli.

**Tests.** `transcoding`, `playback`, `offline` et `mediaanalysis` passent. `TestToneTableInAConversion` échoue sous Windows avec le FFmpeg 9.0.2 de winget, mais aussi sur HEAD : l'échec ne vient pas de ce lot.

### Ce qui reste du lot 1

- La construction officielle avec ce lot (`deploy/package/ffmpeg.sh`, Debian 12, GCC 12), puis les vérifications au bit près sur le Pixel et sur le portable. Rien n'est encore livré.

### Le portable : hybride, « Jamais de pause », autres usages et TV en direct (1.0.0, 2026-12-01, nuit)

Travail d'un agent, arrêté avant la fin à la demande du propriétaire (portable à libérer) : la consommation, la tenue sur 20 min et le vectoriseur n'ont pas été faits. Ryzen 5 5600H, RTX 3050 4 Go, Radeon Vega, Ubuntu 26.04 live. Serveur et FFmpeg de l'archive 1.0.0 publiée, données du banc (`/opt/pf/data`, sauvegardées avant et remises après), comptes membres de test créés pour dépasser 2 conversions par compte, puis effacés avec la remise des données. Jellyfin 12.4. Une passe par cas sauf mention. Bruts : copie dans le dossier de travail de la session (`portable-restants/`).

**Hybride sur la RTX, 7 spectateurs d'Interstellar 4K HDR10** (chacun aussi vite que servi, 60 premières secondes de film ; vitesse = secondes de film par seconde) :

| Option | Sur la carte | 6e | 7e |
|---|---|---|---|
| éteinte (2 passes) | 5, à 3,5-7,2× | refusé | refusé |
| allumée (2 passes) | 5, à 3,2-3,9×, 657-713 Mio de carte chacun | **hybride** à 1,24-1,26×, 185 Mio | **processeur seul** à 1,23× |

Avec l'option, la RTX sert 7 spectateurs au lieu de 5 : le 6e en hybride (borné à un sur une carte de 4 Go), le 7e sur le processeur. Premier segment 0,5-1,9 s sur la carte, 1,3-1,4 s en hybride, 2,6-2,8 s sur le processeur.

**« Jamais de pause » au rythme du film** (7 Interstellar, 2 min de film chacun, client qui lit au rythme du film et compte les attentes) :
- **RTX** : les 5 sur la carte à 2,05-2,09×, sans attente dans les deux réglages. Les 6e et 7e, sur le processeur : « meilleure qualité » 0,92-0,93×, 14-20 attentes, 3,5-4,7 s en tout ; « Jamais de pause » descend en 720p, passe à 0,97-1,01×, 8 attentes, mais **7,5-9,3 s en tout** : sur 2 minutes, la bascule (5 s, le décodage reprend à l'image clé) coûte plus qu'elle ne rapporte. Sur un film entier, les petites attentes du réglage par défaut continueraient ; non mesuré.
- **Radeon** : 4 sur la carte (1,0-1,3×, deux d'entre eux à 0,97× avec 1,2-3,2 s d'attente), puis **deux en hybride à 0,47-0,50×**, 58-69 s d'attente sur 2 min, et **la baisse en 540p n'y change rien** : le décodage sur le processeur est le mur. Le plafond de l'hybride VA-API (un quart des fils, 3 ici) en laisse entrer deux qui ne tiennent pas, et ralentit les autres.

**Autres usages, face à Jellyfin** (premier segment · 30 s prêtes, en s ; ProtoFlix · Jellyfin) :

| Cas | Processeur | RTX | Radeon |
|---|---|---|---|
| AV1 4K (extrait court) | **0,83** · 2,49 | **0,71** · 1,02 | **0,46** · erreur 500 |
| Dolby Vision profil 5, 4K | **1,67** · 8,05 ; 32,3 · 32,4 | **0,54** · 1,38 ; 4,76 · **3,80** | **0,84** ; 17,8 · erreur 500 |
| PGS incrusté, Parfaits 1080p | **0,57** · 1,53 ; 6,7 · **3,0** | **0,54** · 1,12 ; 2,47 · **0,80** | 0,31 ; 4,2 · erreur 500 |
| PGS incrusté, Heart 4K | **1,14** · 2,48 ; 11,7 · **7,3** | **0,66** · 0,78 ; 5,31 · **1,38** | 0,58 ; 11,0 · erreur 500 |
| ASS stylé, Parfaits | ProtoFlix ne l'incruste pas (`subtitle_style_lost` : texte servi à part, styles perdus) ; Jellyfin l'incruste (1,16 · 2,55 s processeur, 0,77 · 0,96 s RTX) | | |

- **Premier segment devant partout**, et **la Radeon sert tout** quand Jellyfin y échoue (AV1, Dolby Vision 5, incrustation).
- **L'incrustation des PGS est notre point faible** : 30 s prêtes 2,2 à 3,8 fois plus tard que Jellyfin (Heart sur la RTX : 5,31 s contre 1,38 s, avec 49 s de processeur contre 2,3 s). Jellyfin incruste sur la carte ; chez nous l'incrustation passe par le processeur.
- **Dolby Vision 5 sur la RTX** : Jellyfin a ses 30 s 20 % plus tôt (3,80 contre 4,76 s) ; sur le processeur, égalité, avec 33 % de processeur en moins chez nous (292 contre 436 s).

**Télévision en direct**, une chaîne de test locale (un extrait en boucle, servi en MPEG-TS et en HLS par FFmpeg sur la machine), 2 min sans attente des deux côtés :
- **HLS** : premier segment **0,16 s** chez nous (RTX), 0,68 s chez Jellyfin (RTX), 3,75 s (processeur).
- **MPEG-TS** : **4,82 s** chez nous (RTX) contre 3,32 s chez Jellyfin (RTX) et 4,78 s (processeur). Notre démarrage sur un flux TS est le plus lent : à creuser (lecture du flux et analyse avant le premier segment).
- ProtoFlix sur le processeur n'a pas été mesuré (arrêt).

## V2, lot 2 : la qualité d'image (2026-12-01, en cours)

Lot 2 de `PLAN-V2.md`. Machines et conditions :
- **Zetta**, avec le FFmpeg de développement `b-pf` du lot 1 et le FFmpeg du banc (libvmaf) ;
- **le portable**, pour le chemin AVX2.

Scènes : Forrest à 150 s, Interstellar à 50 et 110 s, 24 images 1080p 10 bits réduites par le `zscale` du serveur. Le pic est fixé à 1000 nits, sauf mention contraire. Les nouvelles options du filtre de tons (`dither`, `chroma`) sont **éteintes par défaut** : sans elles, la sortie ne change pas.

### Q-1 : le tramage (`dither=1`)

**Le principe.** Un bruit bleu fixe de 64×64 (void-and-cluster, `bench/bluenoise.py`, gardé dans `filters/vf_tonemap_protoflix_noise.h`) remplace le +0,5 de l'arrondi à 8 bits, en luma comme en chrominance. Il est le même à chaque image, pour que l'encodeur ne le paie pas deux fois. Son spectre est presque vide en basses fréquences : 0,01 contre 423 en hautes.

**Ce qu'il coûte.** Rien en vitesse : 0,466 contre 0,469 s de processeur pour 48 images 1080p, sur un fil, en AVX2 (portable, 5 passes).

**Avant l'encodeur, il retire les bandes :**

| Scène | CAMBI sans · avec tramage (moyenne, pires 5 %) |
|---|---|
| Forrest 150 s | 1,07 · 1,29 → **0,002 · 0,002** |
| Interstellar 50 s | 0,47 · 0,87 → **0,49 · 0,50** |
| Interstellar 110 s | 1,18 · 2,39 → **0,49 · 0,50** |

**Mais x264 avec les réglages du serveur (veryfast, CRF 15, plafond 8 Mb/s) le défait.** Il lisse ce bruit faible, et les bandes reviennent :

| Scène | CAMBI après x264, sans tramage | avec |
|---|---|---|
| Forrest | 1,88 · pires 2,23 | 1,90 · 2,22 |
| Interstellar 50 s | 0,83 · 1,27 | 0,75 · 1,21 |
| Interstellar 110 s | 3,38 · 5,04 | **3,82 · 5,62** |

VMAF face à la référence 4:4:4 et taille du flux : égaux à 0,01 près, et ±1,6 %.

**Décision : le tramage n'est pas retenu pour x264 en 8 bits.** L'option reste, éteinte. Elle est à essayer avec les encodeurs des cartes, et elle n'a plus d'objet avec une sortie 10 bits (Q-10).

### Q-11 : l'AQ d'x264, jugée enfin aux bandes

**À CRF 15 fixe**, une AQ plus forte réduit nettement les bandes : sur Interstellar à 110 s, CAMBI passe de 3,38 à 1,99 avec `aq-strength=1.4`, et à 1,75 avec le tramage en plus. Mais elle dépense 30 à 50 % de débit en plus. La vraie mesure se fait donc **à taille égale** : pour chaque réglage, le CRF est cherché par dichotomie jusqu'à 2 % de la taille d'aujourd'hui (`bench/aq-taille-egale.sh`).

| Réglage | CRF trouvé | Interstellar 110 s : CAMBI · VMAF | Forrest 150 s | Interstellar 50 s |
|---|---|---|---|---|
| actuel | 15 | 3,31 (pires 5,04) · 78,35 | 1,88 (2,23) · 79,34 | 0,83 (1,27) · 89,92 |
| tramage seul | 15,1 | 3,82 (5,53) · 78,35 | 1,91 (2,27) · 79,27 | 0,77 (1,25) · 89,88 |
| `aq-strength=1.4` | 16,1-17,3 | **2,99 (4,70)** · 77,90 | **1,52 (1,82)** · 78,93 | **0,71 (1,10)** · 89,49 |
| `aq-strength=1.4` + tramage | 16,1-17,0 | 3,21 (5,16) · 78,12 | 1,38 (1,76) · 78,97 | 0,56 (1,00) · 89,52 |
| `aq-mode=3:aq-strength=1.3` | 17,0-17,3 | 3,13 (4,89) · 78,28 | 1,59 (1,89) · 79,01 | 0,79 (1,19) · 89,80 |

À débit égal, **rien ne gagne à la fois sur les bandes et sur VMAF.**
- Moins de bandes partout avec une AQ plus forte, au prix de 0,07 à 0,45 point de VMAF.
- `aq-mode=3:aq-strength=1.3` reste sous le seuil de refus (−0,5) sur chaque scène, avec moins de bandes sur les trois. C'est le candidat.
- Mais VMAF ne voit pas les bandes, et CAMBI ne voit pas ce que VMAF compte : **le choix se fera à l'œil**, sur Interstellar à 110 s et Forrest, avec des images côte à côte.
- 24 images par scène seulement : à refaire sur les 6 scènes de `PLAN.md` avant toute décision.

### Q-2 : la chrominance bien placée (`chroma=1`)

**D'abord, mesurer ce que le défaut coûte.** Une mire à bords colorés francs (`smptehdbars` sur `testsrc2`, passée en HDR10 4:2:0 « left » par zimg) passe par nos tons, puis est comparée à la référence 4:4:4 en flottants. Elle tombait à **47,0 dB en luma** (les films sont à environ 59 dB).
- Les pires écarts étaient sur des colonnes impaires et sur les bords verticaux de couleur : jusqu'à 23 niveaux 8 bits.
- Sur un aplat de la même couleur, notre filtre donne exactement la référence (Y 60, U 178, V 187) : la courbe n'est pas en cause, c'est la chrominance reconstruite.

**Le défaut a trois morceaux :**
1. À l'entrée, chaque pixel impair prenait l'échantillon de chrominance de sa gauche, au lieu du milieu entre ses deux voisins.
2. À l'entrée, les deux lignes de luma d'un bloc reprenaient la même ligne de chrominance, alors qu'en placement « left », celle-ci est à mi-hauteur entre elles.
3. À la sortie, la moyenne 2×2 plaçait la chrominance au centre, alors que l'image reste étiquetée « left ». L'erreur se compensait par hasard avec le défaut 1 tant que les pixels d'une paire avaient la même couleur.

**`chroma=1` corrige les trois :**
- les pixels impairs prennent la moyenne de leurs deux échantillons ;
- chaque ligne prend ¾ de sa ligne de chrominance et ¼ de la voisine de son côté ;
- en sortie, c'est la couleur du pixel pair, moyennée sur les deux lignes.

Sur la mire, ce sont les corrections 1 et 2 qui font le gain en luma. Avec 1 et 2 seulement, U et V reculaient de 3 dB : la sortie 2×2 décalait alors la chrominance d'un quart d'échantillon. La correction 3 l'a réglé.

PSNR face à la référence 4:4:4 (16 bits), les deux côtés étiquetés pareil :

| | Y | U | V |
|---|---|---|---|
| Mire, actuel | 46,98 | 50,48 | 49,79 |
| Mire, `chroma=1` | **57,83** | **50,51** | **50,07** |
| Forrest 150 s, actuel → `chroma=1` | 58,87 → 58,91 | 59,78 → 59,94 | 58,72 → 59,00 |
| Interstellar 50 s | 59,97 → 60,15 | 60,41 → 60,59 | 59,88 → 60,00 |
| Interstellar 110 s | 60,01 → 60,17 | 60,80 → 60,84 | 59,50 → 59,58 |

**Égal ou meilleur partout**, et +10,9 dB en luma sur les bords colorés : le texte, les sous-titres incrustés dans l'image, l'animation.

**Coût, puis allégé.** La première version coûtait +26 % du temps du filtre en AVX2 (0,592 contre 0,469 s pour 48 images, un fil) et +18 % en SSE4.1 sur Zetta. Deux changements l'ont réduite :
- **Lecture en place.** En entrée planaire (la chaîne processeur du serveur), les blocs intérieurs lisent les trois lignes de chrominance directement, au lieu de les recopier valeur par valeur. La copie ne reste que pour les bords de ligne et le P010 : +9,7 % du filtre sur Zetta.
- **Mélanges en entiers 16 bits.** Le mélange des lignes (3 × la sienne + la voisine) et la somme des pixels pairs et impairs se font en entiers, d'abord, avant une seule conversion en flottants, au lieu de six. C'est le même calcul à l'arrondi flottant près, et le même PSNR au sixième chiffre.

Le filtre seul sur un fil, `dynamic=1`, 5 passes alternées, au repos :

| Machine | sans | `chroma=1` | surcoût |
|---|---|---|---|
| Zetta, i5 M 480 (SSE4.1), 24 images | 0,771 s | 0,818 s | +5,7 % |
| Intel N100 (AVX2), 48 images | 1,133 s | 1,155 s | +1,8 % |
| Portable, Ryzen 5 5600H (AVX2), 48 images | 0,429 s | 0,443 s | +3,3 % |
| Pixel 6, gros cœurs (NEON), 48 images | 1,528 s | 1,654 s | +8,0 % |

Rapporté à la chaîne entière, cela fait moins de 0,3 % sur un Ryzen, où les tons pèsent 7 %, et environ 1,3 % sur Zetta, où ils pèsent 22 %. Sur le Pixel, nos tons processeur ne servent qu'au HLG et au Dolby Vision 5 : le HDR10 passe par le G2D.

**Au bit près face à HEAD (a10af087)**, construits sur le portable (x86) et sur Zetta (arm64, GCC 14), 48 images de Forrest : `dynamic=1`, `peak=1000`, `dynamic=1:gather=1`, `dynamic=1:simd=0`, `trc=pq:peak=4000` et `dither=1` sont identiques sur le N100, le portable et le Pixel. `chroma=1` diffère en x86 (l'arrondi du nouveau calcul) et reste identique en NEON.

**`chroma=1` devient le défaut du filtre processeur** (`chroma=0` rend l'ancien comportement). Les filtres CUDA et Vulkan ne l'ont pas encore.

**Fuzzing.** `fuzz/tone.sh` a tourné sous ASan et UBSan, avec `chroma=1` par défaut, sur le portable (GCC 15, chemins AVX2, SSE4.1 et générique) : **2 112 essais, 2 112 réussis, aucune erreur mémoire ni aucun comportement indéfini**, dans le filtre comme ailleurs. Les essais couvrent les tailles impaires et minuscules, les valeurs aléatoires et extrêmes, le P010 et le planaire, en 1 et 4 fils. Ils vérifient donc aussi les nouvelles lectures de chrominance (lignes voisines et échantillon suivant), aux bords de l'image.

**Une fausse piste, notée pour ne pas la refaire.** Le filtre `psnr` de FFmpeg donnait « 30 dB » sur la mire, quelle que soit l'option. Une étiquette de couleur posée d'un seul côté faisait convertir la référence par lavfi avant la comparaison. Il faut étiqueter les deux côtés pareil (`bench/chroma-ref.sh`), ce que `tons-ref.sh` faisait déjà.

### Au bit près

Sans les options, la sortie est identique au bit près en SSE4.1 et en générique (Zetta), sur Forrest avec `dynamic=1`, `dynamic=1:simd=0` et `peak=1000`. En AVX2 (portable), **12 valeurs sur 12,4 millions bougent de ±1** sur 4 images, des arrondis à la limite de 0,5. Le code des options a fait fusionner autrement à GCC les multiplications-additions (FMA). Ce n'est ni meilleur ni pire, et je ne l'ai pas figé.

### Q-3 : la gamme (`gamut=1`), premier essai

Une couleur hors de BT.709 (un canal sous 0) est ramenée vers sa propre luminance jusqu'à y entrer, au lieu d'être écrêtée canal par canal. **On juge face au même rendu sans limite de gamme** : la référence 4:4:4, elle, écrête comme nous, donc elle donnerait raison à l'écrêtage. La distance est le ΔE ITP (BT.2124, `bench/gamut.py` et `gamut.sh`), sur les pixels hors gamme et sur l'image entière.

| Scène | pixels hors gamme | écrêtage (actuel, avec `chroma=1`) | `gamut=1` |
|---|---|---|---|
| Forrest 150 s | 0 % | image 1,247 | 1,247 |
| Interstellar 50 s | 0 % | 0,831 | 0,831 |
| Interstellar 110 s | 0,01 % | **4,73** (95e centile 6,87) | 5,65 (8,12) |
| Forrest 85 s | 0,08 % | **15,08** (16,43) · image 1,605 | 19,97 (22,73) · image 1,686 |
| Interstellar 295 s | 0,24 % | **3,12** (8,62) · image 0,722 | 3,72 (10,45) · image 0,724 |

Les deux dernières scènes ont été trouvées en parcourant les deux extraits toutes les 10 s. Ce sont les seules images qui ont vraiment des couleurs hors gamme : 1,46 et 0,37 % des pixels, à 960 px de large.

**Partout où des couleurs sortent de la gamme, désaturer fait pire qu'écrêter.** ICtCp punit davantage la saturation perdue que le léger décalage de teinte de l'écrêtage. **`gamut=1` est retiré du filtre.**

Sur l'image entière, `chroma=1` rapproche aussi les couleurs : Forrest 85 s 1,652 → 1,605, Interstellar 295 s 0,731 → 0,722.

Les 15 de ΔE ITP de Forrest à 85 s restent grands : l'écrêtage n'est pas bon non plus. La piste suivante est un mappage perceptif, qui garde la teinte en ICtCp et ne réduit la saturation que de ce qu'il faut. C'est à juger face à libplacebo, qui n'est pas dans le FFmpeg du banc.

### P-2 : la bascule de « Jamais de pause » sans rien redécoder (2026-12-01, nuit)

**Pourquoi pas un FFmpeg qui dure.** C'était l'idée P-4 du plan. Les mesures du README la ramènent à peu de chose :
- **Ce qu'un redémarrage coûte, hors travail sur l'image** (N100, sur la carte, sous `strace`) : environ 7 ms de lanceur, puis 130 ms de FFmpeg jusqu'à l'init et 155 ms jusqu'au premier segment, plus quelques dizaines de ms de cache de shaders. Un processus qui dure gagnerait 0,15 à 0,4 s par saut, pour un gros chantier : canal de commande, confinement à reprendre, un plantage qui emporte toutes les lectures du processus.
- **Ce qui coûte vraiment**, après un saut comme après une bascule, c'est le redécodage depuis l'image clé qui précède le point demandé. Un FFmpeg qui dure doit le refaire aussi.
- **Le propriétaire a choisi la bascule d'abord** (2026-12-01).

**Ce que FFmpeg 9.1 sait déjà.** `-reinit_opts pts=…|video_size=…:b=…:force_reinit=1` refait le graphe de filtres de la sortie à la taille donnée et rouvre l'encodeur, à un instant **fixé au lancement**, sans arrêter le décodage. Essayé tel quel avec la commande du serveur : l'encodeur passe bien de 1920×800 à 1280×534 à 6 s. Mais le HLS garde l'init du début : les segments d'après ne se décodent plus.

**0090, fftools : la bascule décidée en cours de route.** `-protoflix_reinit_file <fichier>`.
- FFmpeg lit ce fichier au plus toutes les 100 ms, depuis le fil du graphe vidéo. Chaque ligne entière est une option `-reinit_opts` ; une ligne incomplète attend, et un fichier absent n'est pas une erreur.
- Le serveur n'aura qu'à ajouter une ligne dans le dossier de la conversion, que le moteur confiné lit déjà. Il n'y a ni descripteur ni canal à faire passer par le lanceur.
- Au premier paquet du nouvel encodeur, fftools joint, en plus des nouveaux paramètres (`NEW_EXTRADATA`, ce que FFmpeg faisait déjà), la nouvelle taille (`PARAM_CHANGE`). Sinon, le multiplexeur n'a aucun moyen de la connaître.

**0091, hlsenc : un nouvel init fMP4 quand l'encodeur change.**
- À ce paquet, le segment en cours est coupé. Le MP4 interne est refait à partir des nouveaux paramètres, et son moov va dans `init1.mp4`, à côté du premier (`init.mp4` donne `init1.mp4`, puis `init2.mp4`…).
- La playlist écrit `#EXT-X-DISCONTINUITY` et le nouveau `#EXT-X-MAP` devant le premier segment de la nouvelle taille (RFC 8216, 6.2.1). Les temps continuent : `movflags=+frag_discont+negative_cts_offsets`, comme pour les parties d'aujourd'hui.
- La bascule ne vaut qu'en fMP4, un fichier par segment ; ailleurs, elle est ignorée avec un avertissement.

**Essai** (Zetta, Tulsa 1080p H.264, commande du serveur, x264 `veryfast`, ordre écrit 4 s après le départ pour 10 s de film) :
- Le journal de FFmpeg annonce la bascule, puis « New video parameters (1280x534): init segment init1.mp4 ».
- La playlist liste 6 segments en 1916×800 sous `init.mp4`, puis `EXT-X-DISCONTINUITY`, puis `EXT-X-MAP:URI="init1.mp4"`, puis 10 segments en 1280×534.
- Chaque segment, décodé avec son init : 24 ou 48 images, **aucune erreur**.
- Les temps continuent sans trou (8,02 → 10,02 s).
- Le son court d'un bout à l'autre : 467 paquets jusqu'à 10,2 s, puis 941 à partir de 10,02 s.

**Ce qu'elle gagne** (Zetta, Forrest 4K HDR10, notre chaîne : `zscale` vers 1280×534, `tonemap_protoflix dynamic=1`, x264 `superfast` en 4 fils, son AAC ; bascule vers 960×400 à 2 Mb/s). La mesure : le temps entre la décision et le moment où le film est prêt 6 s plus loin que ce qui était produit à la décision (`bench/bascule.sh`). Deux passes au calme ; une première, faite pendant qu'une autre conversion tournait encore sur Zetta, est écartée.

| Méthode | Passe 1 | Passe 2 |
|---|---|---|
| Relance (aujourd'hui) : arrêt, nouvelle conversion à la fin du dernier segment entier | 8,43 s | 8,58 s |
| **Dans la conversion (0090 + 0091)** | **4,71 s** | **4,65 s** |

**3,8 s de moins à chaque bascule** : le redécodage depuis l'image clé d'avant la coupure a disparu.

**L'image de la nouvelle taille.** Après la bascule, FFmpeg réduit la sortie de `zscale` (1280×534) avec son redimensionnement automatique : deux réductions au lieu d'une. PSNR face à spline36 en 16 bits, 12 images de Forrest 4K vers 960×400 :

| Chemin | Y | U | V |
|---|---|---|---|
| direct (relance) : `zscale` bicubique 4K → 960×400 | 57,32 | 71,25 | 71,49 |
| en deux, redimensionnement par défaut (bicubique) | 54,32 | 69,63 | 69,81 |
| **en deux, `-sws_flags lanczos`** | **59,59** | 69,77 | 69,97 |

Avec `-sws_flags lanczos`, la luma est meilleure que la relance, et la chrominance un peu en dessous (−1,5 dB). Le serveur passera cette option : elle ne touche que ce redimensionnement automatique, puisque notre chaîne nomme `zscale` et `format` elle-même. L'état du pic dynamique repart aussi de zéro à la bascule, puisque le graphe est refait, comme à une relance.

**Ce qui reste à faire, côté serveur** (`keepup.go`, `manager.go`, qui appartiennent aux sessions du transcodeur et « Plusieurs cartes ») :
- passer `-protoflix_reinit_file` et `-sws_flags lanczos` quand « Jamais de pause » est réglé ;
- à la décision, écrire la ligne pour la prochaine frontière de segment, plutôt que d'arrêter et de relancer ;
- servir `init1.mp4`.

La chaîne processeur seulement pour l'instant : sur les cartes, le redimensionnement automatique ne sait pas traiter des images matérielles. Ni hls.js ni ExoPlayer ne sont encore essayés sur cette playlist. Celle-ci a la même forme que celle que le serveur fabrique aujourd'hui en joignant ses parties.

### « Jamais de pause » dans la conversion : le serveur branché sur 0090 et 0091 (2026-12-01)

**Ce que fait le serveur** (`keepup.go`, `ffmpeg/ffmpeg.go`, `ffmpeg/hardware.go`) :
- **Au démarrage**, un essai de 2 s (mire 64×64, x264, HLS fMP4) avec une ligne de bascule écrite d'avance : l'option doit être acceptée (0090) et la playlist doit nommer `init1.mp4` après une discontinuité, avec le fichier présent (0091). Sinon `ResizeInRun` reste faux et la relance d'avant s'applique. C'est le cas du FFmpeg de la 1.0.0 et de tout FFmpeg d'ailleurs : vérifié avec le FFmpeg 9.0.2 de Gyan sur le PC.
- **Au lancement**, une conversion « Jamais de pause » sur le processeur reçoit `-protoflix_reinit_file reinit.txt -sws_flags lanczos` et `movflags=+frag_discont+negative_cts_offsets` dès le départ. Le fichier est relatif au dossier de la conversion. Il n'est pas servi : seuls `index.m3u8`, `initN.mp4` et `segN.m4s` le sont.
- **À la décision** (mêmes règles qu'avant : mesure sur 20 s, mur du décodeur, seulement vers le bas, un cran à la fois), le serveur ajoute une ligne `pts=…|video_size=WxH:b=…:maxrate=…:bufsize=2×…:force_reinit=1`. Elle vaut pour la première frontière de segment (0, 1, 2, 4, 6… s) au-delà de ce que FFmpeg a écrit plus 1,5 s. Rien n'est mesuré avant que la conversion y soit arrivée, puis pendant 4 s. La playlist de FFmpeg est servie telle quelle, avec ses `init1.mp4`, `init2.mp4`…
- **Restent sur la relance :** les cartes et l'hybride, les sous-titres incrustés (graphe complexe, non essayé), et **le HDR ramené en SDR** (voir plus bas). Si la ligne ne peut pas être écrite, c'est la relance ; si une bascule a déjà eu lieu dans la conversion, la taille est gardée, car une partie récrirait `init1.mp4`.

**Essai réel sur le portable.** Conditions : Ryzen 5 5600H, Ubuntu 26.04 live, FFmpeg de `main` construit par `ffmpeg.sh` (sans le pilote VA d'Intel : son édition de liens manquait de mémoire, le portable n'ayant que 7 à 8 Go libres ; rien ne change pour la chaîne processeur), `TestKeepUpTrial` (`KEEPUP_RESTART=1` pour la relance avec le même FFmpeg). Cartes cachées (`InaccessiblePaths`). La conversion est limitée aux fils 0 et 1 (un cœur, deux fils). 12 s après son départ, une autre conversion (x264 `superfast` 1080p sur une mire, aussi vite que possible) prend les mêmes fils jusqu'à la fin. `KEEPUP_NOCAP=1`. « Bascule » : temps entre la décision et le moment où la playlist a 6 s de film de plus qu'à la décision. Une ligne par passe.

| Film, chemin | Bascules (taille) | Bascule | Vitesse après | Attentes en 2 min |
|---|---|---|---|---|
| Forrest 4K HDR10 → 1920×802, dans la conversion (marge 3 s) | → 960×400 | 7,04 s | 0,84 à 0,98× | 30, 11,7 s |
| idem, 2e passe | → 960×400 | 7,39 s | 0,81 à 1,00× | 32, 12,2 s |
| Forrest, relance | → 960×400 | 6,29 s | 1,06 à 1,28× | 6, 4,2 s |
| idem, 2e passe | → 960×400 | 7,36 s | 1,01 à 1,32× | 8, 6,2 s |
| Forrest, code final (relance, HDR) | → 960×400 | 7,38 s | | 8, 6,0 s |
| Heart 4K SDR → 1920×800, dans la conversion (marge 3 s) | → 960×400 | 11,57 s | 0,53 à 0,77× | 38, 48,5 s |
| Heart, relance | → 960×400 | 13,52 s | 0,60 à 0,79× | 43, 48,1 s |
| Parfaits 1080p (client à 6 Mb/s) → 1916×800, dans la conversion (marge 3 s) | → 1280×534 → 960×400 | 9,24 s · 4,84 s | 1,35 à 1,58× | 15, 10,2 s |
| idem, marge 1,5 s | → 1280×534 → 960×400 | 7,33 s · 4,03 s | 1,35 à 1,53× | 12, 7,8 s |
| idem, marge 1,5 s, 2e passe | → 1280×534 → 960×400 | 6,21 s · 5,22 s | | 16, 10,2 s |
| Parfaits, relance | → 1280×534 → 960×400 | 7,02 s · 5,05 s | 1,26 à 1,64× | 10, 11,3 s |
| idem, 2e passe | → 1280×534 → 960×400 (à 110 s) | 6,93 s · 4,91 s | | 8, 7,7 s |

**Ce qu'on en tire :**
- **Avec des tons, la bascule dans la conversion perd.** FFmpeg ne réduit que la sortie de nos filtres. `zscale` et `tonemap_protoflix` continuent donc à 1920×802, et les tons coûtent au pixel. Après la bascule, Forrest tourne à 0,81-1,00× au lieu de 1,01-1,32×, et le lecteur attend deux fois plus (12 s contre 4-6 s). La bascule elle-même ne vient pas plus tôt sur ce processeur rapide (7,0-7,4 s contre 6,3-7,4 s). **Le HDR ramené en SDR reste donc sur la relance.** Le gain de 3,8 s mesuré sur Zetta pour Forrest serait repris, et au-delà, par la vitesse perdue ensuite.
- **Sans tons, les deux chemins se valent sur le portable.** Après la bascule, la vitesse est la même. La bascule est 2 s plus rapide quand le décodage est lourd (Heart 4K : 11,6 s contre 13,5 s), et à peu près égale en 1080p H.264, que ce processeur décode sans peine. Les attentes totales restent dans le bruit d'une passe à l'autre (7,8-10,2 s contre 7,7-11,3 s). Le gain attendu est sur une petite machine au décodage lent, comme Zetta : ce n'est pas mesuré ici.
- **La marge compte.** Tout ce qui précède la frontière est encore fait à la taille qui ne suit pas. Avec 3 s, la première bascule de Parfaits tombait 6 s après la fin de la playlist ; avec 1,5 s, 4 s après. Les deux bascules tombent alors pile sur la grille de 2 s (EXTINF de 2,000 s de part et d'autre, `init1.mp4` puis `init2.mp4`). 1,5 s est retenu.
- **La forme est juste** : un seul `index.m3u8`, `EXT-X-DISCONTINUITY` puis `EXT-X-MAP:URI="init1.mp4"`, puis `init2.mp4`, les numéros qui se suivent. Avec le vrai FFmpeg (`TestResizeWithARealFFmpeg`), le dernier segment lu avec `init1.mp4` est bien en 640×360.

**Pour aller plus loin, côté FFmpeg :** que la ligne de bascule puisse aussi changer la taille de `zscale`, ou refaire le graphe à partir d'une nouvelle description. Les tons se feraient alors à la nouvelle taille, et le HDR pourrait passer par ce chemin.

**Pas vérifié :** hls.js, ExoPlayer/Media3 et Safari sur la playlist de FFmpeg (même forme que celle des parties, que hls.js lit sans attente) ; une petite machine (Zetta, N100) avec le code du serveur ; les cartes, qui restent sur la relance.

### « Jamais de pause » : la bascule avec sa chaîne de filtres (0103), N100 (2026-12-11)

**Conditions.**
- **La machine :** le N100 du collègue, compte protoflix, 14:37-14:55 UTC. Au départ, charge 0,07 et rien de lourd. Entre deux passes, 20 s de pause seulement : la charge sur 1 min affichait encore 1,7-2,2 au lancement de chaque passe, le reste de la passe précédente.
- **Le paquet de la session Étude :** `pause-n100.tgz`, sha256 412ea65b…, vérifié. Il contient le FFmpeg 9.1-protoflix Linux construit à l'image Debian 12 du paquet, avec 0090, 0091 et 0103, et `keepup.test` de la branche `claude/jamais-de-pause` (`TestKeepUpTrial`).
- **Le banc :** chaîne processeur seule (`KEEPUP_CPU=1`), sur 2 cœurs de 4 (`taskset -c 2,3`). À partir de 12 s, un x264 concurrent prend les mêmes cœurs (mire 1080p, `superfast`, 2 fils, 120 s de mire). Il finit vers 50-55 s de lecture : c'est le saut de vitesse qu'on voit alors.
- **La mesure :** 120 s jouées comme un lecteur, en temps réel. `restart=1`, la relance d'avant ; `restart=0`, la bascule dans la conversion.
- **Les films :** en cache, lus une fois avant la première passe. La première passe de relance (à froid) est écartée. Elle donne 7,87 s de bascule et 3 attentes, 6,9 s en tout.
- **Le palier :** chaque passe part en 1920×802 (Forrest) ou 1920×800 (Heart), et descend d'un coup en 960×400.

| Film, chemin | Décision (film listé · lecture) | Bascule | Vitesse après (avec le x264) | Attentes en 2 min (la plus longue) |
|---|---|---|---|---|
| Forrest 4K HDR10, relance | 14,0 s · 17,7 s | 6,72 s | 0,62 pendant, puis 1,11 à 1,17× | 6, **6,4 s** (3,0) |
| idem, 2e passe | 14,0 s · 17,9 s | 6,78 s | 0,50 pendant, puis 1,10 à 1,14× | 5, **6,7 s** (2,6) |
| Forrest, dans la conversion (0103) | 20,0 s · 22,9 s, bascule à 18,4 s de film | **5,82 s** | 0,92 pendant, puis 1,24 à 1,33× | 7, **4,2 s** (2,6) |
| idem, 2e passe | 18,0 s · 22,8 s, bascule à 17,5 s de film | **5,11 s** | 0,90 pendant, puis 1,10 à 1,14× | 8, **5,3 s** (2,8) |
| Heart 4K SDR (témoin, sans tons), relance | 10,0 s · 17,5 s | 11,06 s | 0,43 pendant, puis 0,56 à 0,98× | 14, 17,3 s (6,3) |
| Heart, dans la conversion | 8,0 s · 12,3 s, bascule à 6,2 s de film | **8,78 s** | 0,65 à 0,80×, puis 1,15× | 15, **12,6 s** (4,5) |

- **Premier segment :** 2,10-2,39 s sur Forrest, 2,48-2,68 s sur Heart, pareil dans les deux chemins. Sur les deux films, la première attente (2,4-4,5 s) est celle du départ.
- **La méthode est bien celle demandée :**
  - relance : « never pause: the conversion does not keep up, lower size » ;
  - bascule dans la conversion : « … lower size in the run ».
- **Avec 0103, la bascule dans la conversion ne perd plus en HDR sur le N100 ; elle gagne.**
  - Elle est prête 1 à 1,7 s plus tôt (5,1-5,8 s contre 6,7-6,8 s).
  - Le lecteur attend moins en tout (4,2-5,3 s contre 6,4-6,7 s).
  - La vitesse après la bascule est au moins égale (1,10-1,33× contre 1,10-1,17× tant que le x264 tourne, puis 1,50-1,58× des deux côtés).
  - Les attentes sont plus nombreuses (7-8 contre 5-6), mais plus courtes : elles tombent avant la bascule, la décision venant plus tard.
  - Sur le portable le 1er décembre, sans 0103, ce chemin tournait à 0,81-1,00× et faisait attendre 12 s contre 4-6 s. Les tons à la nouvelle taille règlent cela.
- **Ce tableau a un biais**, expliqué ensuite par la session Étude : le x264 concurrent partait 12 s après le lancement du script, pas 12 s après le début de la lecture. La détection du matériel passe avant la lecture et prend un temps variable : le concurrent tombait donc à un moment différent d'une passe à l'autre (vitesses avant la décision de 0,50-0,62 contre 0,90-0,92). Le temps de bascule et la vitesse après restent valables, pas le total des attentes. Les deux « at » du journal ne mesurent pas la même chose, et c'est voulu : la relance donne l'endroit où la nouvelle partie reprend, la bascule dans la conversion la frontière où FFmpeg changera de taille, toujours devant le film listé. Remesuré ci-dessous.
- **Témoin sans tons (Heart, une passe chacun) :** la bascule dans la conversion est prête 2,3 s plus tôt (8,8 contre 11,1 s), et le lecteur attend 4,7 s de moins (12,6 contre 17,3 s). Sur 2 cœurs pris par un x264, le N100 ne suit pas le décodage 4K même en 960×400 tant que le concurrent tourne (0,56-0,98×).
- **Pas vérifié ici :** une deuxième passe de Heart, un film entier, la chaîne de la carte (laissée de côté par le banc).

**Avec le concurrent à 12 s de lecture** (même jour, 14:58-15:31 UTC, paquet `pause-n100-v2.tgz`, sha256 fe003b57…, banc de bc150c5c).
- **Le concurrent :** `KEEPUP_COMPETE_AT=12`, lancé par le banc lui-même à 12 s de lecture, sur les mêmes cœurs, jusqu'à la fin des 120 s ; `pause.sh` ne le lance plus.
- **Les passes :** au moins 60 s entre deux, chacune lancée une fois la charge sur 1 min retombée sous 0,5 (0,07 à 0,49 au départ). Première passe de relance à froid écartée : deux bascules (1280×534 puis 960×400, 10,11 s et 7,07 s), 4 attentes, 9,7 s en tout.
- **Le reste :** même FFmpeg, mêmes films, même chaîne processeur sur 2 cœurs.

| Film, chemin | Décision (film listé · lecture) → taille | Bascule | Vitesse après | Attentes en 2 min (la plus longue) | Film joué |
|---|---|---|---|---|---|
| Forrest 4K HDR10, relance | 28,0 s · 28,7 s → 960×400 | 8,49 s | 1,14 à 1,29× | 3, **5,4 s** (4,8) | 114,3 s |
| idem, 2e passe | 32,0 s · 33,7 s → 960×400 | 6,39 s | 1,14 à 1,29× | 4, **4,3 s** (2,9) | 115,4 s |
| Forrest, dans la conversion (0103) | 28,0 s · 28,7 s → 1280×534 ; 60,0 s · 63,7 s → 960×400 | **5,61 s** ; 3,51 s | 0,91 à 0,95× ; puis 1,12 à 1,31× | 10, **2,9 s** (1,0) | 116,2 s |
| idem, 2e passe | 30,0 s · 28,7 s → 1280×534 ; 62,0 s · 63,7 s → 960×400 | **6,32 s** ; 4,72 s | 0,89 à 0,93× ; puis 1,08 à 1,28× | 7, **3,1 s** (2,3) | 116,2 s |
| Heart 4K SDR (témoin), relance | 24,0 s · 28,6 s → 960×400 | 10,02 s | 0,77 à 0,92× | 35, 21,3 s (4,4) | 96,1 s |
| Heart, dans la conversion | 20,0 s · 23,5 s → 960×400 | **6,46 s** | 0,75 à 0,93× | 34, **17,9 s** (2,7) | 99,1 s |

- **Avant le concurrent, les passes sont maintenant pareilles** : premier segment en 1,31-1,33 s (Forrest), 1,44-1,46 s (Heart), et 1,53-1,54× (Forrest) ou 1,27× (Heart) sur les 10 premières secondes. La ligne « competing x264 from 12 s of playback » est dans chaque passe.
- **Forrest, HDR : la bascule dans la conversion fait encore mieux que la relance.**
  - Attentes : 2,9-3,1 s en tout contre 4,3-5,4 s, la plus longue 1,0-2,3 s contre 2,9-4,8 s.
  - Bascules : 3,5-6,3 s contre 6,4-8,5 s.
  - Film joué : 116,2 s contre 114,3-115,4 s.
  - Elle décide au même moment de la lecture (28,7 s), mais sa mesure voit la conversion plus rapide (0,89-0,95× contre 0,74-0,84×). Elle choisit donc d'abord 1280×534, qui tient presque (0,89-0,95×), puis 960×400 vers 64 s.
  - La relance descend d'un coup en 960×400 et fait attendre plus longtemps pendant la bascule.
- **Heart, sans tons :** sur 2 cœurs partagés jusqu'au bout avec le x264, le N100 ne suit pas le décodage 4K même en 960×400 (0,75-0,93× dans les deux chemins), d'où 34-35 attentes. La bascule dans la conversion reste devant : 6,5 s contre 10,0 s, 17,9 s d'attente contre 21,3 s, la plus longue 2,7 s contre 4,4 s.
- Fichiers : `~/cmp/usages/logs/pause-v2` sur le N100 (sortie complète de chaque passe, `run.out`, `run.sh`).
- Fichiers : `~/pause/logs` sur le N100 (journal complet de chaque passe, `run.out`) ; le script lancé est `pause.sh` à l'identique, plus un `tee` vers le journal complet.

**La bascule lue par hls.js 1.7.4, avec le son (tour, Windows, 2026-12-11 soir).**
- **Montage :**
  - Le serveur lance la conversion par `Engine.Start`, avec la tour en FFmpeg 9.1 et 0103.
  - Source : 24 s de `testsrc2` 1920×800 en 10 bits PQ (ffv1) et un `sine` 880 Hz à 48 kHz (flac).
  - Conversion en 1280×534 avec les tons et l'AAC stéréo, puis `Resize(640, 266)`.
  - La lecture se fait dans Chromium (le panneau navigateur de l'application) : `hls.min.js` du dossier `web/`, la playlist servie en local.
  - Témoin : la même conversion, sans `Resize`.
- **Les fichiers sont justes :**
  - Les images sont toutes là, 72 + 504 = 576, comme le témoin.
  - Après la bascule, les PTS sont ceux du témoin à l'image près (3,0833 s pour la 73ᵉ image, 7,2083 s pour la 172ᵉ).
  - Le son ne change pas : AAC continu de 0 à 23,98 s.
  - Le son et l'image restent donc calés : la bascule ne décale rien.
  - Même rapport d'aspect des pixels de part et d'autre (801:800).
- **hls.js :**
  - La taille passe de 1282×534 à 641×266 au début du segment 3 (cc=1), sans erreur fatale.
  - Le tampon garde un trou de 77 ms à la jonction (`0,000-2,923 3,000-24,077`) : hls.js recolle la partie suivante à partir de l'heure de la playlist.
  - Il le saute seul : `bufferStalledError` puis `bufferSeekOverHole`, non fatals, pour un arrêt d'environ 0,1 s.
  - Sans son (essai 0103 du midi, 1920×800 → 960×400), on voit le même trou de 84 ms (`0,083-8,083 8,167-16,167`).
  - C'est le recollage de hls.js aux discontinuités, pas le contenu. Il est très petit à côté des 3 à 6 s de la bascule.
- **ExoPlayer :** pas encore essayé, il faut la TV ou le téléphone.

### `chroma=1` sur Nvidia (2026-12-01, nuit)

Le noyau CUDA de `tonemap_protoflix_cuda` fait maintenant comme le filtre processeur, avec l'option par défaut `chroma=1` (`chroma=0` rend l'ancien comportement). Pour chaque bloc 2×2, il lit trois lignes de chrominance et l'échantillon suivant, avec les mêmes calculs entiers que le processeur. La chrominance du bloc est celle des pixels pairs, moyennée sur les deux lignes.

Sur la RTX 3050 du portable, les mêmes images passent dans les deux filtres. Écart entre processeur et carte : Y 71,71 · U 75,74 · V 72,78 dB avec `chroma=0`, et Y 71,86 · U 75,26 · V 72,32 dB avec `chroma=1`. Ce sont les seuls écarts de calcul flottant, les mêmes qu'avant. L'option change l'image de la même façon des deux côtés : écart entre `chroma=0` et `chroma=1`, 25,133 dB en luma sur la carte comme sur le processeur.

**Vulkan aussi.** `tonemap_protoflix_vulkan` fait de même : `chroma` passe dans les constantes des deux shaders, et le shader des tons lit les échantillons voisins avec les mêmes codes entiers que le processeur. Comparaison sur le portable, sur une vraie entrée 10 bits (Forrest, 12 images 1920×800 `yuv420p10le`), sur ses deux cartes Vulkan :

| | processeur / Vulkan, `chroma=0` | processeur / Vulkan, `chroma=1` | effet de l'option, processeur | effet de l'option, Vulkan |
|---|---|---|---|---|
| Radeon Vega (RADV) | Y 69,60 · U 72,88 · V 69,65 | Y 69,77 · U 71,80 · V 68,58 | Y 67,31 · U 57,98 · V 59,59 | Y 68,35 · U 57,99 · V 59,70 |
| RTX 3050 | Y 69,61 · U 72,88 · V 69,63 | Y 69,76 · U 71,81 · V 68,66 | (le même) | Y 68,36 · U 57,99 · V 59,70 |

La carte suit le processeur aux écarts de calcul flottant près, avec ou sans l'option, et l'option change l'image de la même façon des deux côtés. Les trois filtres de tons (processeur, CUDA, Vulkan) ont maintenant `chroma=1` par défaut.

### Q-4 : la courbe BT.2390 en option (`curve=bt2390`, 2026-12-01, nuit)

**Le calcul.** L'EETF de la recommandation ITU-R BT.2390 (5.4.1) est définie dans le domaine PQ. Elle garde les codes sous un genou KS = 1,5 × maxLum − 0,5, puis rejoint le blanc de la cible par une spline d'Hermite.
- Notre filtre calcule déjà l'indice entier du code PQ de chaque canal BT.2020 : le plus fort des trois indexe directement une table de gain de 8 193 valeurs (32 Ko, dans le cache L1). Les canaux gardent leurs rapports, comme avec Hable.
- La table est refaite quand le pic bouge de 0,2 % ou plus.
- La cible est le blanc de l'image SDR, celui de la normalisation de Hable : 100 nits avec le pic du film, 203 avec le pic de chaque scène, comme libplacebo.
- Seulement en PQ : le HLG et le Dolby Vision gardent Hable.
- **Hable reste le défaut**, et la sortie est identique au bit près quand l'option n'est pas donnée. Le propriétaire choisira à l'œil, sur la TV, à l'aveugle.

**Contrôle.** Un aplat gris à 50,2 nits, avec un pic de 1000 nits, donne Y 175 en BT.2390 et 122 en Hable. Le calcul à la main donne 180 sans compression : 50 nits sont déjà au-dessus du genou pour ce pic (0,598 contre 0,514), donc légèrement comprimés, comme il se doit.

**Luminosité moyenne** (Y 8 bits, 24 images 1080p) :

| Scène | Hable, pic 1000 | BT.2390, pic 1000 | Hable, `dynamic=1` | BT.2390, `dynamic=1` |
|---|---|---|---|---|
| Forrest 150 s | 71,5 | 97,5 | 82,4 | 79,4 |
| Interstellar 50 s | 64,1 | 86,7 | 65,5 | 71,1 |
| Interstellar 110 s | 48,6 | 63,0 | 55,0 | 53,4 |

Avec le pic du film, BT.2390 éclaire nettement les tons moyens, que Hable assombrit (le reproche du plan). Avec le pic de chaque scène, les deux courbes sont proches.

**Vitesse** (Zetta, SSE4.1, un fil, 24 images, 3 passes) : BT.2390 prend 0,807 à 0,811 s, contre 0,830 à 0,843 s pour Hable. La lecture de table coûte moins que la division.

**Pour le choix à l'œil** : six scènes de 10 s (Forrest 85, 150 et 240 s ; Interstellar 50, 110 et 295 s), avec la chaîne de lecture (`dynamic=1`), en Hable et en BT.2390. Elles sont encodées par x264 en CRF 12 `medium`, pour que l'encodeur ne compte pas. A et B sont tirés au hasard pour chaque scène, et la clé est à part (`bench/aveugle.sh`, sur Zetta dans `/root/v2/aveugle`). CUDA et Vulkan n'ont pas encore l'option : ils l'auront quand le choix sera fait.

**Le choix du propriétaire (2026-12-01, matin) : Hable reste le défaut, et l'AQ d'x264 reste celle d'aujourd'hui.**
- **Comment il a regardé** : sur la TV de référence (Hyundai 4K), dans deux vidéos où A et B passent côte à côte, chacun en 1920 de large, donc en pleine résolution. Chaque scène passe deux fois. Les vidéos ont été fabriquées à partir des extraits à l'aveugle (x264 CRF 8, le même traitement des deux côtés) et copiées dans `Movies` sur la TV.
- **Ce qu'il a vu** : « A est peut-être un poil plus contrasté, mais les différences sont minimes ». D'après la clé, A était BT.2390 dans 5 scènes sur 6. BT.2390 est donc à peine plus contrasté.
- **AQ** (`aq-mode=3:aq-strength=1.3` contre le réglage actuel, à taille égale) : aucune différence vue.
- **Décision** : on reste comme ça. BT.2390 reste une option du filtre processeur, et n'est pas portée sur CUDA ni Vulkan. Le réglage AQ candidat n'est pas retenu.

### BUILD-1 : le vectoriseur de GCC 12 sur amd64, mesuré (2026-12-01, nuit)

**La décision à prendre.** Le propriétaire a demandé de mesurer sur amd64 le correctif d'une ligne qui garde le vectoriseur de GCC 12 (`0051`, préparé par la session Architecture ; voir « Le vectoriseur de GCC 12 dans nos constructions »). On ne l'adopte que s'il gagne au moins 3 %.

**Les deux FFmpeg.**
- Construits sur la tour, dans un conteneur `debian:12` (GCC 12.2), avec les sources de HEAD (a10af087) et les mêmes options de durcissement que `build.sh`.
- Les composants de la chaîne processeur du serveur : HEVC, H.264, AAC, `zscale`, nos tons, x264, HLS.
- La seule différence est `0051`. Avec lui, le binaire passe de 40,8 à 43,7 Mo : le vectoriseur a bien travaillé.
- x264 et zimg sont ceux de Debian 12, les mêmes des deux côtés.

**Au bit près, sur le portable (Ryzen 5 5600H, AVX2) et le N100 (AVX2).**
- checkasm entier : 7 049 tests sur le portable, 7 088 sur le N100, tous réussis, avec et sans.
- 12 sorties identiques sur chaque machine : décodage, `zscale` + tons, x264 sur un fil, AAC, sur Forrest, Interstellar et Heart, 24 images ou 20 s de son à partir de 20 s.

**Vitesse.** La commande du serveur (décodage, `zscale`, tons, x264 `veryfast` CRF 15 plafonné, AAC stéréo, HLS fMP4), 30 s de film, 5 passes alternées, machines au repos. Fils du serveur : 6 et 12 sur le portable, 2 et 4 sur le N100. Médianes, temps écoulé · temps processeur :

| Machine, film | sans | avec | écart |
|---|---|---|---|
| Portable, Forrest | 10,15 s · 99,6 s | 10,23 s · 100,0 s | +0,8 % · +0,4 % |
| Portable, Interstellar | 11,49 · 112,7 | 11,50 · 112,7 | 0 |
| Portable, Heart | 9,81 · 99,0 | 9,82 · 99,5 | +0,1 % · +0,5 % |
| N100, Forrest | 24,18 · 91,3 | 24,23 · 91,3 | +0,2 % · 0 |
| N100, Interstellar | 25,31 · 95,0 | 25,38 · 95,1 | +0,3 % · +0,1 % |
| N100, Heart | 24,32 · 90,8 | 24,34 · 90,9 | +0,1 % · +0,1 % |

**Aucun gain, sur aucune des deux machines** : les écarts sont dans le bruit, et plutôt un rien en défaveur du vectoriseur. Le C qu'il vectorise ne pèse rien dans la chaîne : x264, zimg, le HEVC et nos tons ont leur propre code vectoriel. **`0051` n'est pas retenu**, comme sur ARM. Le passage à un autre compilateur reste écarté, par la même décision.

### Q-10 : du HEVC Main 10 en SDR sur Nvidia, sans arrondi à 8 bits (2026-12-01, nuit)

**L'option.** `tonemap_protoflix_cuda=…:p010=1` sort du P010 : le SDR en 10 bits, au lieu du NV12. `hevc_nvenc -profile:v main10` l'encode, étiqueté BT.709. Il n'y a plus d'arrondi à 8 bits, celui qui fait les bandes dans les dégradés : x264 défaisait notre tramage (Q-1), et cette sortie le rend inutile. Par défaut, rien ne change (`p010=0`).

**Mesure.** Sur la RTX 3050 du portable, un extrait de Forrest 4K HDR10 (318 images, copié tel quel) passe par NVDEC, `scale_cuda` Lanczos vers 1920×800, puis nos tons avec un pic de 1000 nits. NVENC `p4 tune hq`, VBR 4 Mb/s plafonné, mêmes réglages pour les trois. Les sorties sont notées sur Zetta face à la référence 4:4:4 en flottants de `tons-ref.sh`, ramenée en `yuv420p10` (même courbe, sans structure ni arrondi).

| Sortie | Taille | VMAF (pires 5 %) | PSNR Y · U · V | CAMBI moyen (pires 5 %) |
|---|---|---|---|---|
| H.264 8 bits (aujourd'hui) | 6,72 Mo | 97,57 (92,81) | 41,63 · 50,24 · 50,85 | 5,20 (11,36) |
| HEVC 8 bits | 6,49 Mo | 97,48 (92,65) | 41,26 · 50,43 · 51,07 | 4,60 (10,53) |
| **HEVC Main 10, tons en P010** | **6,40 Mo** | 97,20 (92,50) | **44,89 · 51,74 · 52,30** | **1,24 (3,55)** |

**Avec 5 % de débit en moins** :
- **quatre fois moins de bandes**, sous le seuil visible (5) même sur les pires images, contre 11 aujourd'hui ;
- **+3,3 dB en luma** et +1,3 à +1,5 dB en chrominance ;
- VMAF −0,37 (pires 5 % : −0,31), sous le seuil de refus (−0,5). VMAF ne voit pas les bandes.

C'est la sortie à donner aux clients qui lisent le HEVC Main 10 en SDR (Android TV, Safari, Chrome avec décodage matériel). Le choix selon le client, et l'essai au démarrage, sont côté serveur. **Vulkan aussi** : `tonemap_protoflix_vulkan=…:p010=1` sort du P010, y compris dans les surfaces VA-API (`vaapi_out`), pour `hevc_vaapi`/`hevc_qsv` en Main 10 sur Intel et AMD. Sur le portable, même entrée 10 bits, face à la sortie P010 de CUDA : PSNR en 10 bits Y 70,36 · UV 73,41 dB, écart maximal de 6 codes sur 1023, sur la Radeon comme sur la RTX. C'est l'écart entre le PQ calculé (Vulkan) et le PQ en table (CUDA). Pas encore encodé ni noté au CAMBI sur une carte Intel ou AMD.

**Une fausse piste du banc, notée.** Le premier VMAF tombait à 2 : `setpts=N` ne donnait pas la même échelle de temps au Matroska (1/1000) et au NUT (1/24), et lavfi appariait des images différentes. Il faut `settb=1/24,setpts=N` des deux côtés.

#### Q-10 branché dans le serveur, remesuré avec le FFmpeg officiel (2026-12-10)

**Le serveur.** Un film HDR mappé en SDR pour un client qui lit le HEVC Main 10 (sa règle HEVC déclare 10 bits) sort en HEVC Main 10 SDR, quand la carte fait les tons avec notre filtre et le sait en 10 bits (`ToneFilterP010`, essayé au démarrage par la chaîne exacte de lecture ; capacité `card_tones_10bit` dans l'administration). Sinon rien ne change : HEVC Main ou H.264 en 8 bits. Pas avec un sous-titre dessiné (l'incrustation sur la carte travaille en 8 bits). Nvidia d'abord ; Vulkan, VA-API et QSV à suivre.

**Mesure.** RTX 3050 du portable, FFmpeg officiel (`pfdev/off`), la chaîne exacte du serveur : NVDEC, `scale_cuda` Lanczos vers 1920 de large, nos tons `dynamic=1`, NVENC `p4 tune hq`, VBR 12 Mb/s (le débit de la carte en 1080p). 20 s à 300 s du film. Référence : la même chaîne en P010, sans encodage (FFV1). Notes sur Zetta (libvmaf, PSNR et CAMBI), les deux côtés en `yuv420p10le`.

| Sortie | Forrest : VMAF · PSNR Y/U/V · CAMBI moyen (pire) · taille | Interstellar |
|---|---|---|
| H.264 8 bits (aujourd'hui) | 99,50 · 53,5/55,3/54,6 · 11,5 (17,3) · 29,7 Mo | 97,95 · 53,5/55,5/55,3 · 3,5 (5,4) · 29,0 Mo |
| HEVC Main 8 bits | 99,53 · 53,7/55,8/55,2 · 11,7 (17,4) · 29,2 Mo | 97,97 · 53,8/56,0/55,7 · 3,7 (5,5) · 23,4 Mo |
| **HEVC Main 10 SDR** | **99,65 · 56,5/59,7/58,5 · 0,9 (2,6) · 24,9 Mo** | **98,18 · 56,7/59,7/59,6 · 0,6 (1,5) · 20,5 Mo** |

- **Les bandes disparaissent** : CAMBI de 11,5 à 0,9 sur Forrest (le seuil visible est 5), de 3,5 à 0,6 sur Interstellar.
- **+3 dB en luma, +4 dB en chrominance**, VMAF un rien meilleur, et **12 à 16 % de fichier en moins** que le HEVC 8 bits au même plafond.
- La référence est en 10 bits : l'arrondi à 8 bits fait partie de ce qui est compté, c'est le défaut que cette sortie retire.
- **Coût** : 60 s de film en 3,76-3,77 s contre 3,61-3,66 s en HEVC 8 bits (Forrest), 4,80-4,81 contre 4,63-4,67 (Interstellar) : 3 à 4 % de carte en plus, processeur égal.

Reste l'essai sur la TV : elle n'a jamais reçu de HEVC 10 bits en SDR. Un refus y serait appris par appareil (ADR 0065) et la ramènerait au 8 bits.

**Sur AMD et Intel, par Vulkan (même jour).** La chaîne Vulkan de bout en bout (AMD) donne ses tons en 10 bits à `hevc_vulkan -profile:v main10` ; celle entre le décodeur et l'encodeur VA-API (Intel) les donne en P010 à `hevc_vaapi -profile:v main10`, avec ou sans la copie. Essayé au démarrage par la chaîne de la carte (`vulkanSDR10`). Au démarrage sur le portable, avec le FFmpeg officiel : `ToneFilterP010` vrai sur la RTX (CUDA) et sur la Vega (Vulkan).

Vega du portable (RADV), même extrait et même référence que plus haut, VBR 12 Mb/s :

| Sortie | Forrest : VMAF · PSNR Y/U/V · CAMBI moyen (pire) · taille | Interstellar | 20 s en |
|---|---|---|---|
| HEVC Main 8 bits | 98,45 · 52,6/55,1/54,0 · 11,9 (17,4) · 29,9 Mo | 96,79 · 51,1/54,7/54,0 · 4,0 (5,6) · 29,9 Mo | 4,27-4,34 s · 5,50-5,54 s |
| **HEVC Main 10 SDR** | **98,66 · 55,2/58,3/56,5 · 1,4 (3,0)** · 29,6 Mo | **96,96 · 52,6/57,3/56,3 · 0,7 (1,7)** · 29,7 Mo | 4,25-4,26 s · 5,41-5,42 s |

Les mêmes gains que sur la RTX (les tons Vulkan, à 6 codes sur 1023 de ceux de CUDA, comptent dans l'écart à la référence), sans aucun coût : la Vega va même 1 à 2 % plus vite. L'encodeur AMD remplit son débit dans les deux cas. Intel : non mesuré, le N100 était pris ; la chaîne est essayée au démarrage et retombe en 8 bits si elle échoue.

### E-1 : en-têtes NVENC 13.0, une copie 11.1 pour les vieux pilotes, et les nouvelles options mesurées (2026-12-10)

**Le choix (propriétaire) : un seul FFmpeg, deux encodeurs.** `build.sh` passe à nv-codec-headers 13.0.19.1 (pilote 570 ou plus). Le correctif 0100 compile `nvenc.c` une seconde fois sur l'`nvEncodeAPI.h` 11.1, installé en `ffnvcodec11/`. Il donne `h264_nvenc11` et `hevc_nvenc11`, qui marchent dès le pilote 470.57. Le serveur essaie l'encodeur récent au démarrage, sinon la copie 11.1 (`Hardware.NVENC11`). La TV en direct fait de même. CUDA et NVDEC chargent les mêmes 132 fonctions avec les deux en-têtes : rien d'autre ne dépend du pilote.

**Vérifié sur la RTX 3050 du portable (pilote 620.73.04)**, avec un FFmpeg réduit puis le FFmpeg du paquet (`deploy/package/ffmpeg.sh`, Debian 12) :
- HEVC identique au bit près entre `hevc_nvenc` et `hevc_nvenc11` (testsrc2 1080p, p4, 4 Mb/s). En H.264, les deux fichiers ont la même taille et ne diffèrent que de 2 octets, au début du flux, avant toute image.
- **Pilote simulé en 12.1** (une bibliothèque placée devant `libnvidia-encode.so.1`, qui transmet tout et n'annonce que l'API 12.1, comme un pilote 535) : `h264_nvenc` et `hevc_nvenc` refusent de s'ouvrir (« minimum 570 »), et les copies `…_nvenc11` encodent.
- **Windows (tour, 2026-12-10, 22 h 28 - 23 h 14, propriétaire absent, demandé par la session Architecture).** `build-windows.sh` de HEAD (`git archive`, 6c1cfa1c) dans le shell UCRT64 de MSYS2, `JOBS=12`, `nice`.
  - Première passe arrêtée par `configure` : libass manquait dans MSYS2 (la liste de l'en-tête la demande depuis les sous-titres ; la tour avait été préparée avant). Installée : `pacman -S mingw-w64-ucrt-x86_64-libass` (0.17.5, avec libunibreak).
  - Seconde passe : `ffmpeg.exe` et `ffprobe.exe` construits (58 Mo chacun), mais **le script finit en erreur** à sa vérification des DLL : « ffmpeg.exe dépend de dwrite.dll, hors de Windows ». libass et HarfBuzz de MSYS2 lient `DWrite.dll` (DirectWrite, les polices du système), `USP10.dll` (Uniscribe) et `RPCRT4.dll`. Les trois sont des DLL de Windows depuis Vista : **il faut les ajouter à la liste de `build-windows.sh`.** Pas fait ce soir : `engine/ffmpeg` entre dans la clé du cache des paquets de la 1.2.0 (016b31fedddd06d7), déjà construits et vérifiés. À faire après la version.
  - Vérifié à la main à la place du script : seules des DLL de Windows et `api-ms-win-crt-*`, et ASLR haute entropie, DEP et `DYNAMIC_BASE` en place sur les deux programmes.
  - Sur la GTX 1080 (pilote 582.78) : `h264_nvenc`, `h264_nvenc11`, `hevc_nvenc` et `hevc_nvenc11` s'ouvrent. La copie 11.1 donne les mêmes images encodées que l'encodeur 13.0 (mêmes `framemd5` des paquets, fichier plus long de 2 octets, comme sous Linux ; testsrc2 1080p, 60 images, p4, 4 Mb/s).
  - La chaîne du serveur, NVDEC, `scale_cuda`, nos tons CUDA avec `dither=1` puis `h264_nvenc11` `-delay 0` à 12 Mb/s, marche sur Forrest 4K HDR10.
  - libass rend un sous-titre ASS (Arial, trouvée par DirectWrite ; accents et guillemets justes).
  - Non essayé : un vrai pilote antérieur au 570 sous Windows ; la tour n'en a pas.
  - **Corrigé après la publication de la 1.2.0 (2026-12-11, 00 h 10) :** `dwrite.dll`, `usp10.dll` et `rpcrt4.dll` ajoutées à la liste de `build-windows.sh`. Reconstruit sur la tour depuis zéro dans le même dossier (`JOBS=12`, `nice`) : **le script va au bout** (exit 0) en 20 min 26 s. Mêmes tailles de `ffmpeg.exe` et `ffprobe.exe` qu'à la passe précédente. Sur la GTX 1080 : les quatre encodeurs s'ouvrent avec les mêmes `framemd5` qu'avant, la chaîne CUDA tramée vers `h264_nvenc11` marche, et libass donne le même PNG à l'octet près.

**Les nouvelles options, sur cette Ampere.** La carte accepte le filtre temporel (`-tf_level 4`, il exige `-bf 4`) en H.264 comme en HEVC, `-tune uhq` en HEVC, et `-lookahead_level`.
- **Incompatible avec `-delay 0`** (le réglage du serveur qui économise 36 Mo de carte par conversion) : avec, le filtre temporel échoue (« Failed locking bitstream buffer ») et UHQ fait planter FFmpeg. Sans `-delay 0`, tout marche. Les images B seules (`-bf 4`) donnent le même fichier avec ou sans.
- `lookahead_level` n'a aucun effet sans `-rc-lookahead` : le fichier est identique à l'octet près.

**Mesure.** La chaîne exacte du serveur : NVDEC, `scale_cuda` Lanczos vers 1920 de large, nos tons `dynamic=1`, NVENC `tune hq`, VBR plafonné. Extrait de 20 s à 300 s des versions longues de Forrest et Interstellar (4K HDR10). Référence : la même chaîne en P010 (`p010=1`), sans encodage (FFV1). Notes sur Zetta (libvmaf 3.2.1, VMAF moyen et pires 5 %, PSNR Y/U/V, CAMBI moyen et pires 5 %), les deux côtés en `yuv420p10le`. Le portable compilait du Go pour une autre session pendant les encodages : seules les notes de qualité comptent, aucun temps n'est relevé.

12 Mb/s (le débit de la carte en 1080p ; H.264 en p3 comme le serveur, HEVC en p4) :

| Variante | Forrest : VMAF (pires) · PSNR Y · CAMBI · taille | Interstellar |
|---|---|---|
| H.264 aujourd'hui | 99,52 (96,90) · 53,2 · 11,47 · 30,5 Mo | 97,99 (97,11) · 53,4 · 3,29 · 31,0 Mo |
| H.264 `-bf 4` | 99,50 (96,92) · 53,4 · 11,45 · 29,3 Mo | 97,95 (97,06) · 53,5 · 3,26 · 28,7 Mo |
| H.264 `-bf 4 -tf_level 4` | 99,45 (96,85) · 53,0 · 11,57 · 29,2 Mo | 97,97 (97,07) · 53,2 · 3,30 · 28,4 Mo |
| HEVC aujourd'hui | 99,53 (96,92) · 53,7 · 11,66 · 30,0 Mo | 97,94 (96,99) · 53,5 · 3,68 · 24,2 Mo |
| HEVC `-bf 4` | 99,53 (96,93) · 53,7 · 11,66 · 28,8 Mo | 97,95 (97,05) · 53,5 · 3,65 · 23,9 Mo |
| HEVC `-bf 4 -tf_level 4` | 99,45 (96,69) · 53,2 · 11,72 · 28,9 Mo | 97,95 (96,92) · 53,2 · 3,69 · 23,6 Mo |
| HEVC lookahead 16, niveau 2 | 99,50 (96,73) · 53,6 · 11,66 · 30,8 Mo | 97,73 (96,41) · 52,9 · 3,74 · 30,4 Mo |
| HEVC `-tune uhq` | 99,44 (96,63) · 53,2 · 11,70 · 29,8 Mo | 97,81 (96,53) · 52,8 · 3,71 · 28,2 Mo |

4 Mb/s (lecture à distance ; tout en p4) :

| Variante | Forrest : VMAF (pires) · PSNR Y · CAMBI · taille | Interstellar |
|---|---|---|
| H.264 aujourd'hui | 98,79 (95,22) · 50,9 · 11,83 · 10,0 Mo | 97,49 (96,19) · 51,2 · 3,81 · 9,7 Mo |
| H.264 `-bf 4` | 98,74 (95,27) · 50,8 · 11,82 · 9,9 Mo | 97,44 (96,12) · 51,1 · 3,82 · 9,3 Mo |
| H.264 `-bf 4 -tf_level 4` | 98,76 (95,35) · 50,7 · 11,87 · 9,9 Mo | 97,52 (96,21) · 51,0 · 3,86 · 9,3 Mo |
| HEVC aujourd'hui | 98,83 (95,19) · 51,3 · 11,52 · 10,0 Mo | 97,52 (96,38) · 51,7 · 3,70 · 9,2 Mo |
| HEVC `-bf 4` | 98,80 (95,09) · 51,3 · 11,51 · 9,9 Mo | 97,47 (96,31) · 51,5 · 3,70 · 8,8 Mo |
| HEVC `-bf 4 -tf_level 4` | 98,76 (95,14) · 51,0 · 11,60 · 9,9 Mo | 97,56 (96,44) · 51,4 · 3,76 · 8,9 Mo |
| HEVC `-tune uhq` | 98,73 (95,02) · 50,8 · 11,56 · 10,1 Mo | 97,37 (96,39) · 50,8 · 3,75 · 9,7 Mo |

**Verdict : rien à brancher sur cette carte.**
- Toutes les variantes restent à ±0,1 VMAF des réglages actuels, aux deux débits. Le filtre temporel gagne au mieux 0,04 à 0,08 sur Interstellar, qui a du grain, et perd autant sur Forrest. Il coûte toujours 0,2 à 0,5 dB de PSNR : il lisse ce que la référence garde.
- UHQ et le lookahead font moins bien partout, et ne tiennent pas le plafond à 12 Mb/s (+1,2 à +6,2 Mo sur Interstellar). Les variantes VBR qui finissent plus petites que le plafond prouvent seulement que l'encodeur n'avait pas besoin de plus.
- Aucune ne retire les bandes : CAMBI ne bouge pas (11,5 à 11,9 sur Forrest). Seul le 10 bits les retire (Q-10).
- Elles demandent toutes de renoncer à `-delay 0`, donc 36 Mo de carte par conversion, et le filtre temporel ajoute 4 images de retard.
- Ce que les en-têtes 13.0 apportent vraiment : `av1_nvenc` sur Ada et après (E-2), et UHQ sur Ada, que cette Ampere n'a pas, à juger sur une RTX 40 le jour où il y en a une.

### Q-11 sur NVENC : les bandes du H.264 8 bits de la carte (2026-12-10, soir)

**Le constat.** Le H.264 8 bits que la RTX sert aux clients qui ne lisent pas le HEVC 10 bits a des bandes nettes. CAMBI vaut 11,5 sur Forrest, alors qu'elles se voient à partir de 5. Pour x264, le propriétaire a déjà tranché le 1er décembre (Q-11, plus haut : l'AQ renforcée n'a montré aucune différence à l'œil). Ici, ce sont les réglages de NVENC, et le tramage du passage de 10 à 8 bits, que nos tons CUDA n'ont pas.

**Mesure.** Mêmes conditions que E-1, juste au-dessus : RTX 3050, FFmpeg du paquet aux en-têtes 13.0, 20 s à 300 s des versions longues, référence en P010 sans encodage, notes sur Zetta. H.264 `tune hq` comme le serveur : p3 à 12 Mb/s, p4 à 4 Mb/s, `-delay 0`.
- Le tramage est imité : nos tons CUDA sortent en P010, l'image est descendue, puis notre filtre processeur fait les tons avec `dither=1` (bruit bleu statique). « Tons processeur » est le même chemin sans tramage : c'est la base de comparaison des variantes tramées.
- `zscale=dither=ordered` et `error_diffusion` ne tramaient pas (fichiers identiques à l'octet près, et identiques au chemin sans tramage) : écartés.

| Variante | Forrest 12 Mb/s : CAMBI (pires) · VMAF (pires) · PSNR Y | Interstellar 12 Mb/s |
|---|---|---|
| Aujourd'hui (tons CUDA) | 11,47 (16,01) · 99,52 (96,90) · 53,2 | 3,29 (5,24) · 97,99 (97,11) · 53,4 |
| AQ temporelle | 11,46 (16,02) · 99,52 (96,91) · 53,2 | 3,48 (5,28) · 97,95 (97,06) · 53,1 |
| AQ spatiale (force 8) | 11,38 (15,97) · 99,38 (96,59) · 52,6 | 3,11 (5,09) · 97,87 (97,02) · 52,9 |
| AQ spatiale, force 15 | 11,31 (15,86) · 98,90 (95,56) · 51,4 | 3,08 (5,06) · 97,52 (96,64) · 51,8 |
| Tons processeur, sans tramage | 11,46 (16,01) · 99,52 (96,91) · 53,2 | 3,30 (5,24) · 97,87 (96,97) · 53,3 |
| Tons processeur tramés | 10,50 (15,28) · 99,51 (96,90) · 52,8 | 2,11 (4,92) · 97,83 (96,93) · 52,8 |
| **Tramés + AQ spatiale** | **7,93 (14,12)** · 99,34 (96,48) · 52,0 | **0,84 (2,06)** · 97,68 (96,80) · 52,2 |

À 4 Mb/s, rien ne marche : le tramage ne survit pas à l'encodeur (Forrest 11,85 contre 11,82), tramé + AQ spatiale ne gagne que sur Interstellar (3,07 contre 3,82) et perd 0,3 à 0,5 de VMAF, l'AQ spatiale seule perd jusqu'à 0,6, et en force 15 jusqu'à 2. Les tailles restent à ±3 % du plafond partout.

**Ce que ça dit.**
- L'AQ de NVENC seule ne retire presque rien (−0,1 à −0,2 de CAMBI), et l'AQ temporelle rien du tout.
- Le tramage seul retire peu sur Forrest et un tiers des bandes sur Interstellar.
- **Les deux ensemble, à 12 Mb/s, retirent les bandes d'Interstellar** (3,29 → 0,84, pires images 5,24 → 2,06), et un tiers de celles de Forrest (11,5 → 7,9, encore au-dessus du seuil). Il en coûte 0,18 à 0,31 de VMAF face à la base de même chemin, sous le seuil de refus (−0,5), et 0,7 à 1,2 dB de PSNR : le bruit ajouté compte comme une erreur, ce qui est attendu.
- Seul le 10 bits retire vraiment les bandes de Forrest (0,9, Q-10).

**Ce qu'il faudrait pour le brancher :** le tramage dans `tonemap_protoflix_cuda` (et Vulkan), puis `-spatial-aq 1` à 12 Mb/s et au-dessus, pour les clients 8 bits seulement. VMAF ne voyant pas les bandes, le choix se fait à l'œil, comme pour x264 le 1er décembre. Le propriétaire décide.

**Le tramage dans `tonemap_protoflix_cuda` (`dither=1`, même soir).** Le noyau lit le même bruit bleu 64×64 que le filtre processeur, aux mêmes places (luma, puis U et V décalés), envoyé avec les autres tables (16 Ko de plus). Sans effet avec `p010=1`. Vérifié sur la RTX 3050, FFmpeg du paquet :
- `dither=0` donne l'image d'avant au bit près (`framemd5` de 48 images, Forrest et Interstellar).
- Face au filtre processeur tramé : 0,6 à 1 % des échantillons diffèrent d'un niveau, 0,001 à 0,01 % de deux, jamais plus (arrondis des flottants).
- Vitesse : aucun coût visible (480 images 4K décodées, mises à l'échelle et tonnées en 1,18 et 1,41 s, avec ou sans, 3 passes alternées).
- Notes à 12 Mb/s, mêmes conditions que le tableau :

| Variante | Forrest : CAMBI (pires) · VMAF (pires) · PSNR Y | Interstellar |
|---|---|---|
| Tons CUDA tramés | 10,58 (15,52) · 99,52 (96,90) · 52,8 | 2,14 (4,81) · 97,95 (97,06) · 52,8 |
| Tons CUDA tramés + AQ spatiale | 7,93 (14,15) · 99,34 (96,50) · 52,0 | 0,84 (2,08) · 97,80 (96,96) · 52,2 |

Face à aujourd'hui : −0,18 et −0,19 de VMAF, CAMBI 11,47 → 7,93 et 3,29 → 0,84.

**L'essai à l'œil** (`cote-a-cote-forrest.mp4` et `-interstellar.mp4`, faits sur le portable par le script de `~/pfdev/nvaveugle.sh`) : 6 scènes de 10 s (Forrest 85, 150 et 240 s ; Interstellar 50, 110 et 295 s), la chaîne exacte du serveur à 12 Mb/s, aujourd'hui contre tramé + AQ spatiale. A à gauche, B à droite, chacun en 1920 de large, tirés au hasard par scène, la clé à part ; gardés par x264 CRF 8 (les deux côtés pareil), chaque scène deux fois. Le serveur ne change pas tant que le propriétaire n'a pas regardé.

**Le verdict du propriétaire (2026-12-10, soir) : « rien vu ».** Il a regardé les deux vidéos sur la TV de référence (Hyundai 4K, copiées dans `Movies`). La clé : le côté tramé était à droite pour Forrest 85 s et Interstellar 50 s, à gauche pour les quatre autres scènes. Il n'est pas sûr pour autant : « soit j'ai pas fait gaffe, soit c'est pas passé à la TV ». Second essai, le même soir : 12 paires d'images fixes en PNG, vues à 100 % sur le PC (6 scènes, à 3,3 et 7,1 s ; tramage du filtre processeur, à un niveau du CUDA). Verdict : « franchement moi je vois pas ». **Décision définitive : le serveur reste comme il est.** `dither` reste une option éteinte du filtre CUDA, comme du filtre processeur, et `-spatial-aq` n'est pas branché. Avec x264 le 1er décembre, c'est le deuxième essai à l'œil où une baisse nette de CAMBI (ici 3,3 → 0,8 sur Interstellar) ne se voit pas sur cette TV : pour les bandes en 8 bits, ne plus compter sur CAMBI seul pour décider. La vraie réponse reste le 10 bits (Q-10) pour les clients qui le lisent.

### Dolby Vision 5 : la table 33³ du RPU aussi dans les tons CUDA (2026-12-11, matin)

**Le changement.** La table de f9808007 (Vulkan) passe dans `vf_tonemap_protoflix_dovi.h` (`DoviBuf`, `tonemap_protoflix_dovi_fill`), commune aux deux filtres de carte. `tonemap_protoflix_cuda` la calcule sur le processeur à chaque RPU nouveau, ne l'envoie à la carte (575 Ko) que quand la remise en forme change, et son noyau la lit par interpolation trilinéaire au lieu d'évaluer à chaque pixel le polynôme ou le MMR de chaque composante. **Change la clé du cache FFmpeg des paquets.**

**Mesure.** RTX 3050 du portable (pilote 620.73), au repos. Le FFmpeg de la 1.2.0 (016b31fedddd06d7, les courbes à chaque pixel) contre le nouveau, construit par `deploy/package/ffmpeg.sh`. Extrait DV5 Mystery Box (`dv5.mkv`, 3840×2160 à 59,94 i/s, 40 s, 2 400 images), mis en 1080p par `scale_cuda` Lanczos.
- **Vitesse**, 3 passes alternées après une passe chaude :
  - décodage, mise à l'échelle et tons, sans encodeur : 6,11 à 6,24 s contre **5,80 à 5,81 s**. Sans les tons, 5,60 s pour les deux : **les tons passent de 0,52 à 0,21 s pour 2 400 images**, 2,5 fois moins ;
  - la chaîne entière du serveur (NVENC p3, 12 Mb/s, `-delay 0`) : 6,45 à 6,92 s contre 6,13 à 6,40 s (−5 à −8 %) ;
  - trois conversions à la fois : 18,57 et 18,76 s contre 17,84 et 18,12 s (−3 %). Le décodeur limite.
- **Fidélité**, dans un seul passage : les mêmes images 1080p P010 passent par les tons CUDA et par les tons exacts du processeur (`tonemap_protoflix trc=dovi`), comparées par `psnr` sur les 2 400 images. Un fichier FFV1 intermédiaire perd les métadonnées DV : à éviter.

| Tons CUDA face aux tons exacts | Y | U | V | Moyenne | Pire image (luma) |
|---|---|---|---|---|---|
| 1.2.0, courbes à chaque pixel | 63,49 | 70,21 | 64,05 | 64,20 | 48,18 |
| Table 33³ | 59,73 | 65,72 | 60,53 | 60,45 | 48,14 |

La table coûte 3,8 dB en moyenne face à l'exact, et rien sur la pire image (la même dans les deux cas, autour de 48 dB). C'est le même écart que celui de la table Vulkan dans la porte de la 1.2.0 (60,2 → 56,9 dB). La nouvelle sortie est à 62,5 dB de l'ancienne sur les 600 premières images : une fraction de niveau sur 8 bits, invisible.
- **Vulkan inchangé :** le code a seulement été déplacé. Mêmes `framemd5` qu'avec la 1.2.0 sur les deux cartes Vulkan du portable (iGPU AMD et RTX, 240 images de `dv5.mkv`, `scale_vulkan` puis nos tons).
- **Non essayé :** un film dont la remise en forme change à chaque image, où la table serait recalculée et renvoyée sans cesse (le coût du calcul de la table sur le processeur reste à mesurer) ; il n'y en a pas au banc.

### DEC-5 : NVDEC sans la marge du désentrelaceur, un spectateur de plus (0092, 2026-12-01, nuit)

**Le constat.** Sur la RTX, c'est la mémoire de la carte qui fixe le nombre de spectateurs. Pour un décodage NVDEC à un fil, FFmpeg réserve :
- les images du DPB du film ;
- **plus 2 images** « pour un filtre de désentrelacement qui garde ses images » (`yadif_cuda`, `bwdif_cuda`) ;
- plus 3 images de travail (`decode.c`).

Une image 4K P010 pèse 25 Mo. Or ProtoFlix désentrelace sur le processeur, jamais sur la carte : la marge de 2 images ne sert à rien.

**0092** retire ces 2 images (`ff_nvdec_frame_params`). Une chaîne qui en aurait besoin les redemande avec `-extra_hw_frames 2`, qui s'ajoute par-dessus.

**Mesures** (RTX 3050 4 Go du portable, chaîne du serveur : NVDEC, `scale_cuda` Lanczos, nos tons `dynamic=1`, `h264_nvenc p4` 8 Mb/s) :

| | sans 0092 | avec 0092 |
|---|---|---|
| Forrest, une conversion, mémoire au plus | 588 Mio | **552 Mio** |
| Interstellar | 680 Mio | **604 Mio** |
| L'Odyssée IMAX | 656 Mio | **604 Mio** |
| 5 conversions à la fois (60 s chacune), carte au plus | 3 255 Mio, 0 erreur | **3 007 Mio**, 0 erreur |
| **6 conversions à la fois** | **la 6e échoue** : « InitializeEncoder failed: out of memory » | **les 6 passent**, 3 641 Mio, 0 erreur |

**Les mêmes images** : le décodage seul de 30 s de chaque film (`framemd5`) est identique au bit près avec et sans 0092.

**Pour le serveur** : son plafond compte 650 Mo par conversion (`nvidiaEncodesFor`). Avec 0092, il peut descendre, après une mesure avec le FFmpeg livré. C'est à la session qui en a la charge.

### Le préchargement de 0041 affiné : lignes alignées, blocs de 16×16 et plus (2026-12-01, nuit)

**Le profil** du décodage HEVC (portable, 2 fils, `perf`) donnait au préchargement de 0041 une part lourde : `ff_prefetch_mmxext`, `hevc_prefetch_plane` et `hevc_prefetch_ref` font ensemble près de 8 % du décodage de Heart (8 bits) et 5 % de celui de Forrest. Il gagne pourtant 15 à 18 % sur les petites machines, en recouvrant les défauts de cache des blocs de référence.

**Deux défauts possibles** :
- **Des lignes en double.** Il avançait de 64 octets depuis une adresse non alignée, puis redemandait le dernier octet : une même ligne de cache pouvait être demandée deux fois.
- **Les petits blocs.** Il préchargeait aussi les blocs de 4×8 et de 8×8, dont la référence est surtout déjà en cache, puisque les voisins viennent de la lire.

**Quatre variantes**, mesurées dans un même binaire d'essai, avec la commande de décodage seul, 240 images 4K à partir de 20 s, passes alternées au calme. Temps processeur moyen :

| Machine, fils | Film | aucun | 0041 | alignées | **alignées, ≥ 16×16** |
|---|---|---|---|---|---|
| N100, 2 fils | Forrest (10 bits) | 11,34 s | 9,80 | 9,77 | **9,79** |
| | Heart (8 bits) | 12,55 | 12,41 | 12,34 | **12,25** (−1,3 %) |
| Portable (Ryzen 5600H), 2 fils | Forrest | 8,77 | 8,38 | 8,41 | **8,42** |
| | Heart | 10,18 | 10,35 | 10,26 | **10,09** (−2,5 %) |
| Portable, 6 fils | Forrest | 14,84 | 14,69 | 14,61 | **14,65** |
| | Heart | 13,13 | 13,27 | 13,11 | **12,95** (−2,4 %) |
| Zetta (sans AVX), 2 fils | Forrest | 24,18 | 21,81 | 21,92 | **21,88** |
| | Heart | 26,94 | 27,23 | 26,56 | **26,35** (−3,2 %) |

**Retenu dans 0041 : chaque ligne de cache une seule fois, alignée, et seulement pour les blocs d'au moins 16×16.**
- Le gain d'origine est gardé partout : Forrest égal à 0,5 % près.
- Le décodage 8 bits gagne de 1,3 à 3,2 % de processeur, et devient même plus rapide que sans aucun préchargement. Avant, 0041 y coûtait un peu.
- Images identiques au bit près à l'ancien 0041 : 72 images de Forrest, Heart et Interstellar à partir de 100 s, sur Zetta (`framemd5`).

Script : `bench/prechargement.sh`. Il s'appuie sur une construction d'essai où `PF_PREFETCH` choisit la variante (0 aucun, 1 l'ancien, 2 alignées, 3 retenue) ; le correctif livré n'a que la variante retenue.

### 0042 : les tables par bloc du HEVC sans appel à `memset` (2026-12-01, nuit)

**Le profil** du décodage HEVC donnait à `memset` environ 2 % du temps. `perf` ne savait pas dire d'où venaient les appels (pas de pointeurs de pile). Une petite bibliothèque préchargée (`bench/appels-memset.c`) les a comptés par site d'appel. Sur 40 images de Heart en 4K :
- **environ 750 000 appels par image** pour remplir une ligne des tables tenues par bloc : modes intra (`tab_ipm`), profondeurs, drapeaux de saut, QP. Chaque appel écrit de 1 à 16 octets ;
- **44 000 appels par image** pour remettre à zéro les coefficients d'une transformée, de 32 à 2 048 octets ;
- le reste, les remises à zéro de début d'image (5 tables, environ 1 Mo par image 4K), ne pèse presque rien en nombre d'appels.

**0042** remplace ces appels par des écritures de taille fixe dans le code, avec exactement les mêmes octets :
- une ligne de table par une, deux ou quatre écritures de 8 octets au plus, selon sa largeur (une puissance de deux) ;
- les coefficients, par une taille constante par taille de transformée, que le compilateur écrit sans appel.

Plus aucun de ces appels ne reste (vérifié avec la même bibliothèque).

**Images identiques au bit près** : 96 images de Heart, Forrest, Interstellar et Avatar (Dolby Vision) à partir de 30 s sur le portable, 48 sur le N100, Zetta et le Pixel (`framemd5`). La série complète s'applique sans décalage (`--fuzz=0`).

**Décodage seul**, passes alternées au calme, temps processeur moyen :

| Machine | Fils, durée, passes | Film | avant | **0042** | écart |
|---|---|---|---|---|---|
| Portable (Ryzen 5600H) | 4 fils, 20 s, 5 | Heart (8 bits) | 19,37 s | **19,12 s** | −1,3 % |
| | | Forrest (10 bits) | 21,26 s | **21,19 s** | −0,3 % |
| N100 | 4 fils, 10 s, 5 | Heart | 14,89 s | **14,78 s** | −0,8 % |
| | | Forrest | 11,66 s | **11,58 s** | −0,6 % |
| Zetta (i5 sans AVX) | 4 fils, 10 s, 5 | Heart | 42,17 s | **41,82 s** | −0,8 % |
| | | Forrest | 30,66 s | **30,57 s** | −0,3 % |
| Pixel 6, un cœur A76 | 1 fil, 36 images, 8 | Heart | 3,505 s | **3,442 s** | −1,8 % |
| | | Forrest | 2,845 s | **2,786 s** | −2,1 % |

- 0042 gagne à **chaque** passe sur le portable, le N100 et Zetta (30 sur 30), et à 15 passes sur 16 sur le Pixel.
- Sur le Pixel, le test à 4 fils a été écarté : la chauffe faisait monter les temps de 15 % d'une passe à l'autre, d'où la mesure sur un seul cœur.
- **Sur toute la chaîne** (décodage, mise à l'échelle, tons, x264, son), le décodage n'est qu'une partie du travail : le gain y tombe à quelques dixièmes de pour cent. Le correctif reste petit, sans risque pour l'image, et il gagne partout.

### BUILD-2 : PGO et LTO sur le décodeur, mesurés et non retenus (2026-12-01, nuit)

**L'essai.** Sur le portable (GCC 15, les sources de 0042 et de toute la série), quatre constructions du même FFmpeg minimal (décodeurs HEVC et H.264, filtre de tons) :
- celle d'aujourd'hui ;
- **PGO** : une construction instrumentée (`-fprofile-generate`), entraînée sur d'autres passages que ceux du chronométrage (Forrest à 200 et 400 s, Heart à 200 s, Interstellar à 300 s, Avatar DV à 100 s, Parfaits H.264 à 100 s, plus les tons), puis reconstruite avec `-fprofile-use -fprofile-partial-training` ;
- **LTO** seule (`--enable-lto`) ;
- **PGO et LTO** ensemble.

Les quatre donnent les mêmes images au bit près (`framemd5`, 48 à 72 images).

**Décodage seul**, 4 fils, 15 s de film à partir de 20 s, 4 passes alternées. Temps processeur moyen :

| Film | aujourd'hui | PGO | LTO | PGO + LTO |
|---|---|---|---|---|
| Heart (HEVC 8 bits) | 15,05 s | **14,72 s (−2,2 %)** | 15,61 s (+3,7 %) | 14,77 s (−1,8 %) |
| Forrest (HEVC 10 bits) | 16,94 s | 17,02 s (+0,5 %) | 17,49 s (+3,2 %) | 17,16 s (+1,3 %) |
| Parfaits (H.264 1080p) | 2,316 s | **2,261 s (−2,4 %)** | 2,263 s (−2,3 %) | 2,248 s (−2,9 %) |

Une première série de 5 passes donnait la même chose pour la PGO : Heart −3,1 %, Forrest +0,7 %, Parfaits −0,9 %.

**Pourquoi c'est peu.** La PGO n'aide que le C. Le décodage 10 bits passe surtout dans l'assembleur de la compensation de mouvement, du filtre de blocs et des transformées, et n'y gagne rien. La LTO seule ralentit le HEVC : l'inlining d'un fichier à l'autre gonfle les fonctions chaudes.

**Non retenu.** Le propriétaire ne change de compilateur ou d'options que pour 3 % au moins (décision transmise le 2026-12-01). Or :
- la PGO ne gagne que 2 à 3 % sur le décodage 8 bits et H.264, et rien sur le 10 bits, le cas le plus lourd ;
- sur la chaîne entière, cela fait moins de 1 % ;
- elle demanderait une construction en deux temps par architecture, et un entraînement sur la machine même pour l'arm64, aujourd'hui compilé de façon croisée.

À reprendre seulement si le décodeur logiciel redevient la plus grosse part sur une cible (ARM sans décodeur matériel, par exemple), avec GCC 12, le compilateur de la construction officielle.

### F-2 : `zscale` vers 720p sur Zetta, avant d'écrire un rapport 1/3 (2026-12-01, nuit)

Le FFmpeg du banc de Zetta (zimg, sans 0070). Forrest 4K HDR10, 5 s à partir de 20 s, 4 fils de décodage, sans son. Temps processeur, deux passes :

| Sortie | Passe 1 | Passe 2 |
|---|---|---|
| décodage seul | 23,25 s | 23,14 s |
| `zscale` 1920×802 (moitié) | 25,50 s | 25,43 s |
| `zscale` 1280×534 (Forrest en 720p) | 25,52 s | 25,59 s |
| `zscale` 1280×720 (autre hauteur, même coût) | 25,69 s | 25,52 s |

- **zimg coûte autant vers 720p que vers 1080p** : environ 2,3 s pour 5 s de film, soit 10 % du décodage.
- 0070 retire 15 à 28 % de ce coût vers 1080p sur Zetta. Un chemin 1/3 du même genre rendrait donc de l'ordre de 0,4 à 0,6 s pour 5 s de film, environ 1 % de la chaîne.
- À noter si on l'écrit un jour : en 2,39:1, la hauteur n'est pas un tiers exact (1604 → 534). Seule la largeur l'est. Il faudrait des coefficients par ligne de sortie à la verticale, ce qui reste simple en SIMD : mêmes coefficients pour toute la ligne. C'est la même chose pour les hauteurs que 0070 refuse aujourd'hui.

### La construction officielle de toute la série V2 (2026-12-01, matin)

`deploy/package/ffmpeg.sh` (Debian 12, GCC 12, plafonné à 6 cœurs) sur la tour, à partir de 1c6753a2, qui contient tout le travail de la nuit (jusqu'à 0042, 0090-0092, `chroma`, `curve`, `p010`). Clé de cache `15494aa299e73e9e` :
- **amd64** : construite en 33 min, dépendances Intel comprises ;
- **arm64** (croisée) : construite en 6 min.

Toute la série s'applique sans tolérance, et rien n'échoue avec GCC 12 ni avec le clang et le glslang de Debian 12 (noyaux CUDA et Vulkan).

**Vérifications** :
- **amd64, sur le portable** : décodage identique au bit près à la construction de développement des mêmes sources (GCC 15), 72 images à partir de 30 s de Heart, Forrest, Interstellar, Avatar DV et Parfaits H.264 (`framemd5`). La chaîne du serveur (`zscale`, `tonemap_protoflix dynamic=1`, x264, AAC, HLS fMP4) tourne, et sa sortie se relit sans erreur. Options présentes : `-protoflix_reinit_file`, `chroma`, `curve` et `dither` sur le filtre processeur, `chroma` et `p010` sur CUDA et Vulkan.
- **arm64, sur le Pixel 6** : les mêmes 48 images que l'amd64 officiel, au bit près, sur les mêmes extraits de Heart (HEVC 8 bits), Forrest (HEVC 10 bits) et Parfaits (H.264).

Rien n'est publié : les deux archives sont dans le cache local, sous la clé ci-dessus.

### Correctifs d'amont postérieurs à 9.1 (0064, 2026-12-04)

**Le point de départ.** FFmpeg a sorti 9.0.3 (2026-11-28) et 8.1.4 (2026-11-30), deux versions de corrections de branches plus anciennes. Il n'y a ni 9.1.1 ni 9.2. La question : ces versions corrigent-elles quelque chose qui manque encore à notre 9.1 (sortie le 2026-11-20) ?

**La méthode.**
- Pour chacun des 1 004 commits de 9.0.2 → 9.0.3 et des 1 040 de 8.1.3 → 8.1.4 : son commit d'origine sur master (« cherry picked from ») est-il déjà dans 9.1 ?
- On regarde aussi les commits de `release/9.1` après la sortie, qui iront dans la future 9.1.1.
- Ensuite, chaque correctif restant est essayé sur 9.1 avec toute notre série : il s'applique tel quel, ou il est déjà là sous une autre forme.

**Résultat.** Presque tout est déjà dans 9.1 (977 et 1 013 commits). Il reste une vingtaine de correctifs absents. Ceux qui touchent ce que nous construisons (`components.sh`) sont repris dans **0064**, en code seulement, sans leurs tests FATE :

| Correctif | Pourquoi il compte |
|---|---|
| hevc : tables de déquantification jusqu'au QP 75 (`c11f95d18`) | HEVC 12 bits : les QP 74 et 75 donnaient une image fausse. Sans effet en 8 et 10 bits, où le QP s'arrête à 63. |
| v210dec : écritures SIMD dans la ligne (`5d04db5c5`) | L'AVX512 débordait sur la ligne suivante, ou au-delà du tampon. |
| oggparsevorbis : en-têtes de plus de 64 Kio (`94110fbc3`, de master) | Un Ogg Vorbis chaîné avec une pochette perdait tout le son après le premier morceau. |
| cavsdec : retour de `decode_pic()` vérifié, résidu effacé après une erreur | Durcissement d'un vieux décodeur que nous gardons. |
| cafdec : 3 correctifs de `release/9.1` | Valeurs de priming hors limites refusées ; tables de paquets CBR et morceaux avant les données. |
| libx265 : `has_b_frames` renseigné (`release/9.1`) | Retard de décodage annoncé au multiplexeur pour le HEVC logiciel. |
| http : fin propre d'un flux de longueur inconnue (`release/9.1`) | Une fin de flux n'est plus prise pour une erreur d'entrée-sortie (TV en direct). |

**Écartés**, parce qu'ils ne touchent pas notre usage :
- l'encodeur Opus (nous n'avons que le décodeur) ;
- `dashdec`, `libaribcaption`, `vulkan_encode_av1`, `dxva2`, `vf_transpose_npp`, `mediacodecenc`, la CENC de `movenc` ;
- `eval` (signes de fonctions que nos expressions n'emploient pas) ;
- LCEVC.

**Déjà réglés dans 9.1** autrement : le code d'erreur de `cuda_transfer_data()` et le retour de `ff_mov_read_chnl()`.

**Vérifié** :
- toute la série s'applique sans tolérance ;
- les six fichiers C touchés (HEVC, v210, CAVS, Ogg Vorbis, CAF, HTTP) compilent sans avertissement avec GCC 14 sur Zetta ;
- `libx265.c` n'a pas pu être compilé là-bas, faute des en-têtes x265 : son changement fait 5 lignes.

**La construction officielle** (2026-12-05, nuit) : `deploy/package/ffmpeg.sh` (Debian 12, GCC 12, 6 cœurs) sur la tour, clé de cache `71fed0cd0d6aabfe`.
- **amd64** : construite en 40 min, dépendances Intel comprises. `libx265.c` y compile, avec tout le reste.
- **arm64** (croisée) : construite en 6 min 30 s.

**Ses vérifications** :
- **amd64, sur Zetta (désormais le Samsung 300E : i5-2450M, Sandy Bridge avec AVX ; les mesures « Zetta » d'avant le 2026-12-04 sont celles de l'ancien ASUS G73Jw, i5 M 480 sans AVX), contre la construction officielle précédente (`15494aa299e73e9e`)** :
  - le décodage est identique au bit près (`framemd5`), sur 48 images à partir de 30 s de Heart (HEVC 8 bits), Forrest et Interstellar (HEVC 10 bits HDR10), et à partir de 0 s de l'extrait H.264 de Q-10 ;
  - la chaîne du serveur produit la même sortie, relue au bit près : Forrest, 5 s à partir de 30 s, `zscale` vers 1080p, `tonemap_protoflix dynamic=1`, x264 veryfast, AAC stéréo, HLS fMP4. Cela fait 121 images et 236 trames audio, relues sans erreur.
- **arm64, sur le Pixel 6** : les mêmes 48 images que l'amd64 officiel, au bit près, sur 3 s de chacun des quatre extraits, découpées en copie de flux.

Comme prévu, rien ne change pour ces films : les correctifs de 0064 touchent des cas qu'ils ne contiennent pas (QP 74-75 en 12 bits, v210, Ogg, CAF, CAVS, HTTP sans longueur).

Rien n'est publié : les deux archives sont dans le cache local, sous la clé ci-dessus.

**Au passage à 9.1.1** : retirer 0064, après avoir vérifié que la version contient bien sa liste.

### Le décodeur HEVC sur Zetta (Samsung 300E), et le filtre de blocs préchargé : non retenu (2026-12-05)

**Profil** (`perf`, 9.1 et toute la série jusqu'à 0064, 2 fils comme le serveur, 10 s à partir de 20 s). Zetta est ici le Samsung 300E : i5-2450M, Sandy Bridge, AVX sans AVX2, 4 fils.

| Fonction | Forrest (HEVC 10 bits) | Heart (HEVC 8 bits) |
|---|---|---|
| `ff_prefetch` (0041), l'attente des blocs de référence | 8,8 à 10,3 % | 5,7 % |
| filtre de blocs vertical, luma (AVX) | 8,3 à 9,1 % | 2,7 % |
| filtre de blocs horizontal, luma | 0,7 % | 1,1 % |
| `ff_hevc_hls_filter` (pilote du filtre de blocs, en C) | 3,9 % | 4,8 % |
| forces de bord (`deblocking_boundary_strengths`, en C) | 3,7 % | 6,2 % |
| SAO, partie C (copies) puis SIMD | 3,5 % + 2,7 % | — |
| résidus et CABAC | 7,4 % | 12,4 % |

**Le filtre vertical attend la mémoire.** Il fait 12 fois le temps de l'horizontal, pour autant de bords. FFmpeg filtre le bloc de 64×64 décodé une ligne de blocs plus tôt (environ 700 Ko d'image en 4K 10 bits). Le bloc a quitté le L2 ; le filtre vertical, qui le touche le premier, paie son retour. Les grandes pages n'y sont pour rien : le noyau de Zetta est en `transparent_hugepage=always`, et 120 des 220 Mo d'un décodage y sont déjà en pages de 2 Mo.

**L'essai : précharger le bloc avant de le filtrer**, luma et chroma, avec les 8 colonnes et les 4 lignes que lisent ses bords. Deux variantes, choisies par une variable d'environnement dans un même binaire : le bloc qu'on va filtrer (1), ou le suivant (2). Images identiques au bit près dans les trois modes. Au profil, le filtre vertical tombe de 8,3 à 1,6 %, mais le préchargement monte de 8,8 à 13,7 % : l'attente se déplace plus qu'elle ne disparaît.

Temps de processeur (`utime`), passes alternées, la première écartée, médiane de 6 :
- Zetta : 2 fils, 8 s ;
- Pixel 6 : un fil sur un cœur A76 (`taskset -c 4`), 72 images.

| | Sans | Bloc filtré (1) | Bloc suivant (2) |
|---|---|---|---|
| Zetta, Forrest | 15,84 s | 15,60 s (−1,5 %) | 15,82 s (−0,1 %) |
| Zetta, Heart | 23,17 s | 23,30 s (+0,6 %) | 23,36 s (+0,8 %) |
| Pixel A76, Forrest | 4,946 s | 4,891 s (−1,1 %) | 4,909 s (−0,7 %) |
| Pixel A76, Heart | 7,062 s | 7,070 s (+0,1 %) | 7,021 s (−0,6 %) |

**Non retenu.** Le gain ne vient qu'en 10 bits, autour de 1 %, à peine au-dessus de l'écart entre passes (Forrest sur Zetta va de 14,5 à 16,1 s selon la chaleur), et Heart perd sur Zetta. Le temps du filtre de blocs reste à prendre par moins d'accès, pas par des préchargements : deux bords de 8 lignes par appel (DEC-3), ou les forces de bord.

### DEC-1 : `-skip_loop_filter noref`, revalidé au VMAF et au CAMBI (2026-12-05)

Ni filtre de blocs ni SAO sur les images que rien ne référence : chez x265, ce sont les B du haut de la pyramide. Aucune autre image n'en dépend : l'écart ne se propage pas. Il ne vaut que pour le décodage sur le processeur (les décodeurs des cartes ignorent l'option). Mesuré sur Zetta (Samsung 300E, i5-2450M) avec 9.1 et toute la série jusqu'à 0064, 8 s à partir de 20 s, 2 fils de décodage comme le serveur.

**Le décodage seul** (processeur, passes alternées, la première écartée, médiane de 4) :

| Film | Filtré | `noref` |
|---|---|---|
| Forrest (HEVC 10 bits HDR10) | 16,24 s | 15,19 s (**−6,5 %**) |
| Heart (HEVC 8 bits) | 23,11 s | 21,55 s (**−6,7 %**) |

C'est plus que les 1 à 3 % de novembre : depuis 0040 à 0042, le filtre de blocs et le SAO pèsent plus lourd dans ce qui reste.

**La chaîne du serveur** (décodage, `zscale` vers 1080p, `tonemap_protoflix dynamic=1` pour le HDR, x264 avec les réglages du serveur à 4 fils, sortie nulle ; processeur / durée, 3 passes) :

| Film | Filtré | `noref` |
|---|---|---|
| Forrest | 82,8 · 84,6 · 83,8 s / 25,9 · 31,3 · 30,7 s | 80,5 · 83,6 · 83,4 s / 25,6 · 30,3 · 30,5 s (environ −1 %) |
| Heart | 78,2 · 79,9 · 78,0 s / 26,2 · 28,7 · 24,0 s | 73,7 · 76,7 · 73,6 s / 24,1 · 26,0 · 21,6 s (environ −5 % de processeur, −8 % de durée) |

Sur Forrest, les tons dominent la chaîne et le gain s'y dilue. Sur Heart (SDR, pas de tons), il se voit davantage. Les passes de Zetta varient avec la chaleur : ce sont des ordres de grandeur.

**L'image.**
- **Avant l'encodeur**, les images 1080p issues des deux décodages (`psnr`, 192 images) :
  - Forrest 63,5 dB en moyenne, 54,1 dB pour la pire image ;
  - Heart 62,1 dB, 59,3 dB au pire ;
  - Interstellar 68,3 dB, 62,7 dB au pire.

  Après la réduction 4K → 1080p, ce qui reste de l'écart est de l'ordre de l'arrondi à 8 bits.
- **Après x264**, chaque sortie est comparée aux images avant l'encodeur du décodage filtré, qui servent de référence. On mesure le VMAF 0.6.1 et le CAMBI, sur 192 images appariées une à une (`setpts=N` : sans cela, la cadence de la NUT et celle de la MKV décalent l'appariement d'une image sur deux).

| Film | VMAF moyen | VMAF des 5 % pires | CAMBI moyen | CAMBI des 5 % pires |
|---|---|---|---|---|
| Forrest | 98,105 → 98,094 | 95,086 → 95,153 | 6,014 → 5,995 | 9,194 → 9,145 |
| Heart | 93,149 → 93,093 | 87,523 → 87,412 | 3,015 → 2,939 | 6,042 → 5,986 |
| Interstellar | 97,516 → 97,541 | 94,622 → 94,627 | 4,459 → 4,452 | 5,069 → 5,076 |

Les écarts de VMAF vont de −0,11 à +0,07, dans les deux sens, à la mesure de la réponse d'x264 au moindre changement d'entrée. Le CAMBI est égal ou un peu meilleur. La référence est le décodage filtré lui-même, ce qui avantage « filtré ».

**Retenu par le propriétaire le 2026-12-05.** L'image est égale aux mesures près, Heart perdant 0,06 point en moyenne et 0,11 sur ses pires images. Le décodage est 6,5 % moins cher.

Le serveur ajoute `-skip_loop_filter noref` avant l'entrée quand il décode du HEVC sur le processeur. Cela couvre le décodage logiciel seul et le mode hybride, où la carte ne fait que les filtres. L'endroit est `prefix` dans `server/internal/transcoding/ffmpeg/ffmpeg.go`, et le test est dans `TestArgsAreBuiltFromTheSpec`.

Ne sont pas touchés :

- les décodeurs matériels : CUDA, VAAPI, et le MFC du Pixel (`hevc_v4l2m2m`) ;
- le H.264, faute de mesure.

### DEC-5 suite : NVDEC ne réserve plus que son DPB, un septième spectateur sur 4 Go (0093, 2026-12-05)

**Où va la mémoire d'une conversion.** RTX 3050 4 Go du portable (Ubuntu 26.04 installé, pilote 620.73.04), construction officielle 0064, chaîne du serveur (`-threads 1`, NVDEC, `scale_cuda` Lanczos vers 1080p P010, `tonemap_protoflix_cuda=dynamic=1`, `h264_nvenc p4` 8 Mb/s). Pic de mémoire du processus FFmpeg (`nvidia-smi`, toutes les 0,1 s), en ajoutant les étapes une à une. Source : 60 s de 4K HEVC Main 10 faites sur place par `hevc_nvenc` (DPB de 6 images, 2 en réordonnancement), les films étant sur Zetta pendant son banc. La mémoire ne dépend que de la taille de l'image et du DPB, pas de ce qu'elle montre.

| Étape | Mo | Écart |
|---|---|---|
| Contexte CUDA seul | 72 | |
| Décodage NVDEC | 480 | +408 |
| + réduction | 530 | +50 |
| + tons | 530 | 0 |
| + NVENC | 626 | +96 |

Sans `-threads 1`, le décodage seul monte à 768 Mo : le serveur le passe déjà.

**Le constat**, par deux compteurs posés pour l'essai dans `nvdec.c` (surfaces prises au plus) et `hwcontext_cuda.c` (images allouées) :
- NVDEC crée **12 surfaces de 25 Mo** pour ce flux, mais **n'en prend jamais plus de 7 à la fois**, soit exactement le DPB annoncé par le décodeur (`max_dec_pic_buffering` + 1).
- Les 5 de trop sont 3 « surfaces de travail » que `nvdec.c` ajoute à sa réserve fictive (« pour la compatibilité » avec `decode.c`), et 2 `extra_hw_frames` que l'outil `ffmpeg` ajoute pour ses files (`ffmpeg_dec.c`).
- Or les deux visent les images gardées en aval. Dans le mode par défaut, chaque image sortie est **copiée** hors de sa surface, dans une réserve à part : 2 images 4K ici. Les surfaces du décodeur ne gardent que son DPB. FFmpeg le sait déjà dans son mode CUarray, qui retire `extra_hw_frames`.

**0093** : en mode copie (ni CUarray, ni `unsafe_output`), les surfaces sont celles que le décodeur annonce, sans ces 5, **plus une** pour l'image en cours. Cette marge d'une image est nécessaire : sans elle, un MPEG-2 avec images B échoue, son `frame_params` annonçant 2 images alors qu'il en faut 3. De même, VP9 annonce ses 8 références sans l'image en cours. Les surfaces des fils d'images (`decode.c`) restent comptées.

**Les mêmes images, au bit près** (`framemd5` du décodage entier, taille de FFmpeg contre 0093, dans le même binaire), et le pic reste sous la réserve :

| Source | Surfaces : FFmpeg → 0093 | Prises au plus |
|---|---|---|
| 4K HEVC 10 bits (`hevc_nvenc`), 1 439 images | 12 → 8 | 7 |
| HEVC 10 bits x265, B-pyramide, 8 images B, 5 références | 12 → 8 | 7 |
| HEVC 10 bits x265, 16 images B, 6 références | 13 → 9 | 8 |
| H.264 x264, B-pyramide, 6 références | 13 → 9 | 7 |
| H.264 x264, 16 images B, 16 références (le pire) | 22 → 18 | 17 |
| H.264 entrelacé (champs, MBAFF) | 11 → 7 | 5 |
| MPEG-2 avec images B | 7 → 3 | 3 |
| MPEG-2, AV1 Main 10, VP9 profils 0 et 2 (échantillons du démarrage) | 7 → 3, 21 → 17, 13 → 9 | 2, 6, 4 |

**Mesures** (même binaire, taille de FFmpeg par `PF_NVDEC_MARGIN=-1` contre 0093, une variable d'essai qui n'est pas dans le correctif livré) :
- **Une conversion** : processus 626 → **506 Mo** ; carte entière 641 → **545 Mo** ; la même durée (60 s de film, 4 passes alternées : 4,65 à 4,96 s des deux côtés).
- **Plusieurs à la fois** (60 s chacune, carte entière au plus) :

| À la fois | Taille de FFmpeg | 0093 |
|---|---|---|
| 5 | 23,5 s · 3 113 Mo | 22,2 s · 2 633 Mo |
| 6 | 26,7 s · 3 771 Mo | 26,7 s · 3 071 Mo |
| 7 | **4 échecs** (« InitializeEncoder failed: out of memory ») | **les 7 passent**, 31,1 s · 3 676 Mo |
| 8 | 6 échecs | 3 échecs |

**Sur 4 Go, 7 conversions 4K HDR10 au lieu de 6**, sans rien perdre en vitesse ni en image.

La série entière, 0093 compris, s'applique sans tolérance et se construit sur 9.1 (portable, en-têtes Nvidia 11.1.5.4 comme `build.sh`).

**Sur les extraits du banc** (copiés de Zetta après son banc ; décodage entier, `framemd5`, mêmes conditions) :

| Extrait | Images | Surfaces : FFmpeg → 0093 | Prises au plus | Images |
|---|---|---|---|---|
| Forrest 4K HDR10 | 3 087 | 11 → 7 | 6 | les mêmes |
| Heart 4K SDR | 2 913 | 11 → 7 | 6 | les mêmes |
| Interstellar 4K HDR10 | 2 897 | 11 → 7 | 6 | les mêmes |
| L'Odyssée DV 8.1 IMAX | 2 914 | 11 → 7 | 6 | les mêmes |
| L'Odyssée HDR10 IMAX | 3 005 | 11 → 7 | 5 | les mêmes |
| Parfaits 1080p H.264 | 3 042 | 15 → 11 | 6 | les mêmes |

Pour un film 4K 10 bits, 4 surfaces de 25 Mo de moins : 100 Mo par conversion.

**0094 : une image sort de NVDEC sans copie (2026-12-05).** Dans le mode copie, chaque image passe deux fois : NVDEC la pose dans une surface de sortie (`cuvidMapVideoFrame`), puis FFmpeg la recopie dans sa réserve (`av_frame_make_writable`), 25 Mo par image 4K. Le mode sans copie (`unsafe_output`) avait été écarté en novembre : il prenait 250 Mo de plus, ses surfaces de sortie étant aussi nombreuses que la réserve. Et il échoue dès que l'aval garde plus d'images qu'il n'a de surfaces.

0094 garde le mode copie, avec **deux** surfaces de sortie au lieu d'une :
- une image à la fois sort sans copie, la surface restant prise tant que l'aval la garde ;
- l'autre surface sert à copier les images suivantes, comme avant, si la première n'est pas encore rendue.

Cela ne peut pas échouer, et la mémoire est la même : la surface ajoutée remplace l'image de la copie.

Essais (RTX 3050, même binaire, nombre de surfaces de sortie réglé par une variable d'essai) :
- **Les mêmes images au bit près** sur les 11 sources du tableau de 0093 : décodage, réduction puis NVENC, et NVENC nourri directement par le décodeur avec 20 images d'avance. Dans ce dernier cas, l'aval garde beaucoup d'images : la copie prend le relais, sans erreur.
- **Une conversion** : la même durée (4,67 à 4,91 s pour 60 s de film), NVDEC menant le pas.
- **6 conversions à la fois** (60 s chacune), carte entière au plus :

| Surfaces de sortie | Durée (3 passes) | Carte |
|---|---|---|
| 1 (FFmpeg) | 26,54 · 26,78 · 26,86 s | 3 095 à 3 119 Mo |
| **2 (0094)** | **26,08 · 26,09 · 26,09 s** | 3 071 à 3 103 Mo |
| 3 | 26,03 · 26,04 · 26,03 s | 3 215 Mo |

- **7 à la fois**, 2 passes : 1 surface 31,0 · 32,9 s, 3 652 à 3 728 Mo ; 2 surfaces **30,3 · 30,7 s, 3 580 à 3 628 Mo** ; 3 surfaces 30,6 · 30,9 s, 3 748 Mo.

**De 1,7 à 2,9 % plus rapide à plusieurs** (jusqu'à 7 % sur une passe à 7), à mémoire égale ou moindre. Trois surfaces ne gagnent rien de plus et prennent 100 Mo. Retenu : deux.

Sur les 6 films du banc, NVDEC seul, réduit puis NVENC, et NVENC nourri par le décodeur : **les mêmes images** entre 0093 seul et 0093 + 0094, dans les trois cas, pour chaque film.

**Essayés sans rien gagner (RTX 3050, même chaîne) :**
- Le chargement des modules CUDA : celui par défaut est déjà paresseux. Forcer `CUDA_MODULE_LOADING=LAZY` ou `EAGER` ne change que 4 à 6 Mo.
- Les surfaces de NVENC (`-surfaces`) : 530 Mo par processus quel que soit le nombre, et la même sortie.

**Reste à faire :** une fois 0093 dans la construction officielle, baisser le compte du serveur. `CardMemory` compte 14 images décodées, il en reste environ 10, et `nvidiaEncodesFor` compte 650 Mo par conversion.

### 0095 : la passe horizontale du Lanczos de `scale_cuda` en tuiles (2026-12-05)

Le Lanczos de `scale_cuda` (FFmpeg 9.1) se fait en deux passes : une horizontale vers un tampon de flottants, puis une verticale qui écrit l'image. Les poids viennent de `ff_sws_filter_generate`, 12 prises par sortie à 2:1, avec des blocs de 32 × 16 fils.

**Ce que coûte chaque morceau**, mesuré sur une image 4K P010 bouclée 3 000 fois vers 1080p (RTX 3050, `-benchmark`, chiffres stables à ±1 %) :

| Variante | Durée |
|---|---|
| Lanczos complet | 3,48 s (1,16 ms par image) |
| Passe horizontale seule (vers 1920 × 2160) | 2,47 s |
| Passe verticale seule (vers 3840 × 1080) | 2,00 s |
| Bilinéaire | 1,58 s |
| Plus proche voisin (le coût fixe) | 1,20 s |

Dans la vraie chaîne (Interstellar, NVDEC → Lanczos → tons → NVENC), le Lanczos coûte 5,5 % d'une conversion seule face au bilinéaire (4,42 s contre 4,18 s). À 6 à la fois, il coûte de 3 à 8 % (24,2 à 25,5 s contre 23,55 s).

**Le goulot est l'unité de textures.** À 2:1, chaque texel est lu par 6 sorties voisines, soit 12 lectures par sortie.

**Ce que fait 0095.** La passe horizontale se fait en tuiles, pour NV12 et P010 :
- chaque bloc lit une fois, par le même `tex2D` aux mêmes coordonnées, les texels que ses sorties partagent ;
- il les range en mémoire partagée, avec les poids du bloc à un pas impair, sans conflit de bancs ;
- la chrominance entrelacée y est rangée en deux rangées de flottants, U puis V ;
- chaque sortie fait ensuite la somme de `Subsample_GenericFloat`, les mêmes poids dans le même ordre : les mêmes flottants.

Le noyau d'origine reste utilisé si les décalages décroissent quelque part, si la tuile dépasse 48 Kio, ou si le noyau manque au module. L'option `tiled=0` remet le code de FFmpeg, pour comparer.

**Les mêmes images au bit près** dans 90 cas :
- sources 4K, 3840 × 1608, 1080p et 3842 × 2162, en NV12 et P010 ;
- 9 tailles de sortie, de 640 × 360 à 3000 × 1600, dont des largeurs impaires de bloc (1918, 854) ;
- sorties NV12 et P010 ;
- comparé à `tiled=0` et au binaire sans 0095 (`framemd5` des images téléchargées).

**Le Lanczos seul** (même boucle de 3 000 images) :

| Sortie | FFmpeg | 0095 |
|---|---|---|
| 1080p P010 | 3,48 · 3,49 s | **3,02 · 3,02 s** (−13 %) |
| 1080p NV12 | 3,49 · 3,50 s | **3,03 · 3,03 s** |
| 720p NV12 | 3,36 · 3,39 s | **2,50 · 2,50 s** (−26 %) |

Coût fixe ôté, la réduction de 4K vers 1080p prend 20 % de temps de moins.

**Dans la vraie chaîne** (Interstellar 4K HDR10, 60 s, la chaîne du serveur) :
- **seule**, 5 passes : 4,41 à 4,50 s de part et d'autre, dans le bruit. NVDEC mène le pas.
- **6 à la fois**, 5 passes alternées : FFmpeg 24,53 · 24,55 · 24,56 · 24,53 · 24,59 s ; **0095 24,12 · 24,29 · 24,32 · 24,34 · 24,37 s**. Soit **−1,1 %**, à chaque passe. La carte au plus : 3 215 à 3 287 Mo des deux côtés.

**La passe verticale en tuiles, essayée et non retenue.** Chaque bloc lit les rangées qu'il partage, puis fait la somme de `Subsample_Generic`, avec un résultat aussi identique au bit.
- 1080p : 3,51 · 3,52 s contre 3,49 · 3,50 s (+0,5 %) ;
- 720p : 3,30 · 3,32 s contre 3,36 · 3,39 s (−1,6 %) ;
- avec la passe horizontale en tuiles : 1080p 3,05 s contre 3,03 s ; 720p 2,46 s contre 2,50 s.

Le cas du serveur (1080p) n'y gagne rien. Le code en moins vaut mieux.

**Une première version** rangeait les texels sans séparer U et V, lisait les poids depuis la mémoire globale et remplissait la tuile avec une division par élément. Elle était plus lente à 2:1 (3,77 s contre 3,52 s) et ne gagnait qu'en 720p.

Le correctif s'applique avec `--fuzz=0` à la suite de toute la série : 52 correctifs, et les fichiers obtenus sont exactement ceux mesurés.

### La mémoire de la carte, suite : pile CUDA (0096), file d'images et `-delay 0` de NVENC, huit conversions sur 4 Go (2026-12-05, soir)

Relevé d'une conversion 4K HDR10 (Interstellar, 20 s, `-threads 1`, chaîne du serveur, pic du processus dans `nvidia-smi`), avec 0093 à 0095 :

| Étape | Avant | 0096 | 0096 + file à 1 + `-delay 0` |
|---|---|---|---|
| Contexte CUDA | 72 Mo | 48 Mo | 48 Mo |
| Décodage | 360-384 Mo | 336 Mo | |
| + `scale_cuda` | 410 Mo | 386 Mo | |
| + tons | 410 Mo | 388 Mo | |
| + NVENC | 530 Mo | 508 Mo | **448 Mo** |

**0096 : le contexte CUDA ne réserve plus de pile d'avance.**
- **Le constat.** Un petit programme a mesuré le contexte seul, au pilote 620.73 sur la RTX 3050. Un contexte neuf garde 1 Kio de pile pour chacun des 30 720 fils que la carte peut faire tourner : 70 Mo au total, 46 Mo avec la pile à 0.
  - Le tas de `malloc` (8 Mio) et la file de `printf` (1 Mio) ne coûtent rien tant qu'ils ne servent pas.
  - Une pile de 256 octets coûte 52 Mo.
- **Le correctif.** 0096 met la pile à 0 dans le contexte que FFmpeg crée lui-même. Le pilote l'agrandit au lancement d'un noyau qui en a besoin :
  - le PTX de `scale_cuda` n'a aucune mémoire locale ;
  - le noyau de tons a 72 octets, soit 2 Mo de regain ;
  - le contexte principal (partagé) et un contexte fourni par l'appelant ne sont pas touchés.
- **Le gain : −22 à −24 Mo par conversion, à chaque étage.**
  - Les mêmes paquets encodés sur Interstellar, L'Odyssée DV, Heart et Parfaits (`framemd5`, 10 s).
  - À 7 conversions à la fois, la carte au plus passe de 3 772-3 780 Mo à 3 642-3 666 Mo, à vitesse égale (28,4 et 29,0 s contre 28,1 et 28,8 s).

**La file d'images de l'outil `ffmpeg` (0080, `-frame_queue_size 1`), mesurée sur Nvidia.** Le serveur ne la passait qu'aux chaînes VA-API.
- Un compteur temporaire dans la réserve d'images CUDA de FFmpeg (`cuda_pool_alloc`) montre ce qui reste en vie :
  - sans encodeur, une seule copie 4K vit entre le décodeur et la réduction ;
  - avec NVENC au bout, il y en a 3 (25 Mo chacune), car le décodeur prend de l'avance.
- `-frame_queue_size 1` en laisse 2 :
  - **−24 Mo par conversion** (508 → 484 Mo) ;
  - les mêmes paquets sur les 4 films ;
  - la même vitesse, seule (4,41-4,42 s contre 4,51-4,54 s pour 60 s) et à 7 (27,9-28,2 s contre 28,0-28,1 s) ;
  - à 7, la carte passe de 3 602-3 618 à 3 450 Mo.

**`-delay 0` de NVENC.** NVENC prend par défaut des images d'avance, autant que ses surfaces moins une. Ce qu'il garde pour cela n'est pas dans les réserves de FFmpeg : le compteur n'y voit aucune image de plus.
- `-surfaces` de 1 à 16 ne change rien : 158 Mo pour NVENC nourri d'une mire 1080p.
- Avec `-delay` à 0, 1, 2, 3 ou 4 : 122 Mo. Avec 8 : 130 Mo.
- **Les mêmes paquets dans tous les cas.**

Dans la vraie chaîne, avec la file à 1 :
- `-delay 0` donne **−36 Mo** (484 → 448 Mo), et `-delay 1` −12 Mo ;
- même vitesse : seule, 4,40-4,46 s contre 4,49-4,51 s ;
- à 7, 27,96-28,19 s contre 28,12-28,39 s, avec la carte à **3 222 Mo contre 3 426-3 450**.

**Huit conversions 4K HDR10 à la fois sur 4 Go** (Interstellar, 60 s chacune, 0096 + file à 1 + `-delay 0`) :
- **Elles passent** : 2 passes de 8, 32,0 et 32,2 s, carte au plus 3 722-3 770 Mo.
- Sans `-delay 0`, 2 à 3 sur 8 échouent ; à 9, 7 échouent.
- Le débit total est celui de 7 (8 × 60 s en 32 s, 1,9 fois le temps réel chacune) : NVDEC mène.

**Mais 8, c'est le bord.** Sur 16 conversions relevées une à une, 15 donnent exactement le flux d'une conversion seule. **Une a perdu une image** : 1 438 au lieu de 1 439, avec un « out of memory » du décodeur. FFmpeg écarte l'image dont la copie n'a pas trouvé de mémoire et continue sans échouer. C'est une perte silencieuse.
- Le serveur doit donc garder sa marge : 7 conversions 4K sur 4 Go, pas 8.
- Faire échouer le décodeur plutôt que d'écarter une image est une piste à part.

**Face à Jellyfin** (relevé du 2026-11-29, plus haut, même RTX) :
- Jellyfin prenait 826 Mo de carte pour une conversion d'Interstellar. Il tenait 4 conversions à la fois, et toutes échouaient à 5.
- Ce soir, une conversion prend environ 450 Mo, et 7 tiennent sans perte. Les deux relevés ne se font pas de la même façon : la carte entière par le serveur d'un côté, le processus par `nvidia-smi` de l'autre. À refaire par `banc_portable.py`.

**Pour le serveur :** il passe désormais `-frame_queue_size 1` aux chaînes Nvidia aussi (`Hardware.FrameQueue1`, essayé au démarrage) et `-delay 0` à NVENC (commit ef661002). Une fois 0093 à 0097 dans la construction officielle, il faudra revoir `CardMemory` et `nvidiaEncodesFor` (suite plus bas).

**0097 : les deux passes du Lanczos en un seul noyau, sans tampon intermédiaire (2026-12-05, nuit).**

Entre ses deux passes, `scale_cuda` garde un tampon de flottants à la taille de sortie en largeur et d'entrée en hauteur. De 4K vers 1080p : 1920 × 2160 flottants de luminance et 960 × 1080 paires de chrominance, **25 Mo**, alloués pour toute la conversion.

0097 fait les deux passes dans un seul noyau, pour NV12 et P010 :
- chaque bloc de 32 × 16 sorties calcule d'abord, en mémoire partagée, les sommes horizontales de toutes les lignes du tampon que ses sorties lisent ;
- ces sommes sont faites comme la passe horizontale les aurait écrites : texels lus par le même `tex2D` aux mêmes coordonnées, mêmes poids, même ordre, la ligne bornée au tampon comme sa lecture par texture l'aurait été ;
- chaque sortie fait ensuite la somme verticale de `Subsample_Generic` depuis la mémoire partagée.

À 2:1, un bloc refait 42 lignes horizontales pour 16 sorties au lieu de 32 : 30 % de calcul horizontal en plus. En échange, le tampon n'est plus écrit puis relu. Sans tampon, le noyau ne sert que si sa tuile tient dans 48 Kio.
- 4K vers 1080p : 19,5 Kio pour la luminance, 37,4 Kio pour la chrominance.
- **Vers 720p (3:1), la tuile de chrominance dépasse** : les deux passes et le tampon restent.

L'option `fused=0` remet le code de FFmpeg, pour comparer.

**Les mêmes images au bit près :**
- les 90 cas de 0095, comparés à `fused=0:tiled=0` et au binaire sans 0095 ni 0097 ;
- les paquets encodés des 6 films du banc (10 s, chaîne du serveur), les mêmes qu'avant 0096 ;
- Interstellar et Parfaits vers 1920 × 802 et 1280 × 536.

**La réduction seule** (image 4K P010 bouclée 3 000 fois) :
- vers 1080p : 3,00 · 3,02 s → **2,89 · 2,91 s (−4 %)** ;
- vers 720p : 2,49-2,50 s des deux côtés (repli sur les deux passes).

**La mémoire d'une conversion** (Interstellar, avec 0096, la file à 1 et `-delay 0`) :
- réduction seule : 386 → 362 Mo ;
- toute la chaîne : **448 → 424 Mo**, à chacune des 3 mesures alternées.

**Huit conversions 4K HDR10 à la fois, flux par flux** (60 s chacune, chaque flux comparé par `framemd5` à la même conversion faite seule) :

| Charge | Durée | Carte au plus | Flux identiques |
|---|---|---|---|
| 8 Interstellar, 4 passes | 31,3 à 31,8 s | 3 554 à 3 626 Mo | **32 sur 32** |
| 2 × Interstellar, Forrest, Odyssée DV, Odyssée HDR10, 2 passes | 31,4 · 31,5 s | 3 370 · 3 436 Mo | **16 sur 16** |
| 9, le même mélange | 35,5 s | 3 774 Mo | 4 sur 9 : cinq perdent 1 ou 2 images (« out of memory ») |

Avant 0097, la carte montait à 3 722-3 770 Mo pour 8, et une image avait été perdue sur 16 flux. **Huit tiennent maintenant avec 470 à 720 Mo de marge**, sans perte sur 48 flux. Le neuvième ne tient pas.

**Reste à faire :**
- Le décodeur qui écarte une image en silence quand la carte est pleine (vu à 9). Il vaudrait mieux que la conversion échoue franchement.
- Le serveur : compter environ 460 Mo par conversion 4K, et non plus 650, quand le FFmpeg en place a 0097. Il faut aussi relever le plafond de 6, posé pour la vitesse d'une GTX 1080, et refaire la mesure dans le vrai serveur : en novembre, une sixième conversion y avait manqué de mémoire alors que le compte la laissait passer.

**Le serveur compte maintenant 8 conversions sur 4 Go, vérifié dans le vrai serveur (2026-12-05, nuit).**

Ce qui change dans le serveur :
- Au démarrage, il essaie l'option `fused` de `scale_cuda` (0097). Elle dit que toute la série 0093 à 0097 est là (`Hardware.LeanCard`).
- Avec elle, `CardMemory` compte 163 Mio et 12 images à la taille codée, plus 2,5 %. C'est 459 Mio pour une 4K 10 bits, au lieu de 724.
- `nvidiaEncodesFor` compte 460 Mio par conversion et plafonne à 8 à partir de Turing (`compute_cap` 7.5 et plus, lu dans `nvidia-smi`). Avant Turing, le plafond reste 6, celui de la GTX 1080.
- Sans 0097, rien ne change.

Mesures d'une conversion, FFmpeg avec 0093 à 0097, file à 1 et `-delay 0` (le plus haut de 2 passes de 30 s) :

| Film | Mémoire de la carte |
|---|---|
| Interstellar 4K HDR10 | 424 · 448 Mo |
| L'Odyssée DV | 424 · 424 Mo |
| Forrest (3840 × 1608) | 368 Mo |
| Heart 4K SDR (8 bits) | 274 Mo |
| Parfaits 1080p H.264 | 202 Mo |

**Dans le vrai serveur sur le portable :**
- **Logiciel :** le serveur de `main` avec ce compte ; le FFmpeg de la série jusqu'à 0097 (`~/pfdev/ffmpeg-93`) ; mode une seule carte, hybride éteint (les défauts).
- **Clients :** 8 comptes (un compte lance 2 conversions au plus), `multi_cartes.py` adapté.
- **Lectures :** 1080p H.264 pour un navigateur, lancées à 0,5 s d'écart, chacune lisant ses 30 premières secondes au plus vite.

Le serveur trouve la chaîne avec `max_encodes` 8.

| Charge | Lectures servies | Premier segment | Durée pour 30 s | Carte au plus |
|---|---|---|---|---|
| 4 Interstellar + 4 Forrest, 3 passes | **8 sur 8** à chaque fois | 0,41 à 1,31 s | 7,4 à 14,1 s | 3 360 à 3 378 Mo |
| 8 Interstellar | **8 sur 8** | 0,41 à 1,44 s | 8,6 à 16,0 s | 3 602 Mo |
| 9 (Interstellar et Forrest) | 8, **la neuvième refusée proprement (503)** | 0,45 à 1,30 s | 7,6 à 14,2 s | 3 378 Mo |

Aucune erreur de mémoire au journal du service. Chaque lecture tient au moins 1,9 fois le temps réel à 8. Le 29 novembre, le même portable en tenait 5 et refusait la sixième ; Jellyfin en tenait 4.

**Pas encore livré :** les correctifs 0093 à 0097 ne sont dans aucune construction officielle. D'ici là, le serveur publié trouve un FFmpeg sans `fused` et garde son compte d'avant.

**Combien d'encodages la carte accepte, et la mémoire de la carte en RAM (2026-12-05, nuit, portable, pilote 620.73.04).**

*Le nombre d'encodages.* Je lance N `h264_nvenc` 640 × 360 en même temps, sans décodage (`testsrc2`, `-re`, 15 s) :

| N | Acceptés | Refus du 13ᵉ et des suivants |
|---|---|---|
| 12 | 12 | aucun |
| 24 | 12 | `OpenEncodeSessionEx failed: incompatible client key (21)` |
| 40 | 12 | même erreur |

Ce pilote GeForce accepte donc 12 encodages à la fois, pas 8. Le refus a son propre code (21), différent d'un manque de mémoire. Le 9ᵉ refusé à 4K plus haut (`InitializeEncoder failed: out of memory (10)`) manquait donc vraiment de mémoire.

Sur une carte de 4 Go, la mémoire bloque avant cette limite. Le plafond de 8 du serveur reste en dessous des 12 même sur une carte plus grande.

*Envoyer en RAM la mémoire d'une conversion qui tourne.* Le pilote a une API de mise en pause par processus (`cuCheckpointProcessLock` / `Checkpoint` / `Restore` / `Unlock`), appelée par un petit outil, `ckpt.c`, sans le kit CUDA. Test : Interstellar 4K HDR10, la chaîne 1080p de 0097 avec `-frame_queue_size 1` et `-delay 0`, 20 s en `-re`. L'envoi en RAM se fait à 6 s, le retour 6 s plus tard.

| Moment | Carte | Notes |
|---|---|---|
| Au repos | 8 Mo | |
| En route | 439 Mo | |
| Mis en RAM (0,31 s) | **341 Mo** | 98 Mo seulement quittent la carte ; le processus passe à 828 Mo de RAM |
| Revenu (0,29 s) | 721 Mo | |
| Fin | — | le décodeur casse : `cuvidMapVideoFrame … CUDA_ERROR_LAUNCH_FAILED` ; 155 images sur 480 |

Ce qu'on en tire :
- La mise en pause ne déplace que la mémoire CUDA ordinaire : le contexte, les images entre filtres, les tampons.
- Les 341 Mo restants appartiennent aux sessions du décodeur et de l'encodeur matériels. Le pilote ne sait pas les déplacer, et la session de décodage ne survit pas au retour.
- Les quatre cinquièmes de la mémoire d'une conversion appartiennent donc au décodeur et à l'encodeur.
- Une vraie « VRAM en RAM » n'existe pas pour cette chaîne. La seule façon de rendre la place d'une conversion en attente est de l'arrêter et de la reprendre à sa position.

**Les 98 Mo de mémoire ordinaire, et ce qui reste à prendre (même soir, même portable).**

Interstellar 4K HDR10, 12 s, la chaîne de 0097 avec file à 1 et `-delay 0`, pic de la carte (`nvidia-smi`, toutes les 0,2 s). Les images encodées sont comparées à une passe seule (`framemd5`).

| Essai | 1 conversion | 4 à la fois | Mêmes images |
|---|---|---|---|
| Comme le serveur | 439 Mo | 1 723 Mo | — |
| `-hwaccel_flags +unsafe_output` | 727 Mo | 2 875 Mo | oui |
| MPS de Nvidia (`nvidia-cuda-mps-control -d`, sans être root) | 467 Mo | 1 737 Mo | oui |
| MPS + `unsafe_output` | 755 Mo | 2 889 Mo | oui |

- **`unsafe_output` coûte +288 Mo.** Le décodeur prend alors autant de surfaces de sortie que sa réserve (`nvdec.c`), au lieu de 2. Le mode « direct » de 0094 fait déjà sortir une image sans copie, la seule qui compte.
- **MPS ne rend rien.** Chaque processus garde sa part de contexte, et le serveur MPS ajoute la sienne.
- **Ce que sont les 98 Mo :** le contexte nu (46 Mo, déjà au plancher depuis 0096, le tas et `printf` ne coûtant rien), plus les 2 copies 4K du travail à la chaîne (une image se décode pendant que la précédente est réduite). Descendre à une seule copie revient à décoder et réduire l'un après l'autre.

**NVENC seul** (mire 1080p NV12 envoyée sur la carte, 4 s, mémoire du processus) : 122 Mo avec les réglages du serveur.

| Réglage | Mémoire |
|---|---|
| Serveur (p4, `hq`, VBR, `-delay 0`, 3 images B par défaut) | 122 Mo |
| `-multipass` désactivé ou `fullres`, `-refs 1`, `-spatial-aq 0`, `-rc-lookahead 0`, `-b_ref_mode middle`, p7, `hevc_nvenc` | 122 Mo |
| `-bf 2` / `-bf 1` / `-bf 0` | 114 / 106 / 98 Mo |
| `-bf 4` | 130 Mo |
| `-tune ll`, p1 | 98 Mo (sans images B) |

Chaque image B coûte 8 Mo. **Leur prix en qualité** se mesure sur l'image 1080p du serveur (réduction et tons) gardée brute, 15 s à partir de 30 s, encodée à 8 puis 3 Mb/s et comparée image par image (PSNR Y, SSIM ; les deux flux sur la même base de temps `settb=1/24,setpts=N`, faute de quoi les paires se décalent) :

| Film | Débit | bf 0 | bf 1 | bf 2 | bf 3 (serveur) |
|---|---|---|---|---|---|
| Interstellar | 8 Mb/s | 51,52 dB · 0,99565 | 51,84 · 0,99594 | 51,92 · 0,99603 | **51,96 · 0,99609** |
| Interstellar | 3 Mb/s | 48,16 · 0,99224 | 49,49 · 0,99379 | 49,39 · 0,99387 | **49,48 · 0,99405** |
| L'Odyssée | 8 Mb/s | 47,23 · 0,99011 | 47,44 · 0,99056 | 47,65 · 0,99095 | **47,73 · 0,99127** |
| L'Odyssée | 3 Mb/s | 43,39 · 0,98127 | 43,53 · 0,98181 | 43,81 · 0,98290 | **43,98 · 0,98373** |
| Forrest | 8 Mb/s | 49,11 · 0,99367 | 49,45 · 0,99399 | 49,69 · 0,99424 | **49,93 · 0,99445** |
| Forrest | 3 Mb/s | 44,96 · 0,98811 | 45,60 · 0,98914 | 45,79 · 0,98956 | **46,08 · 0,99009** |

Chaque image B retirée fait perdre de 0,1 à 1,3 dB, à des tailles de fichier égales ou plus grandes : **on garde 3 images B.**

**Où en est une conversion 4K, en résumé (439 Mo) :**
- le décodeur et l'encodeur matériels, environ 341 Mo, que le pilote seul gère ;
- le contexte, 46 Mo ;
- les deux images du travail à la chaîne, environ 50 Mo.

Rien de ce qui reste ne part sans perte de qualité ou de vitesse.

**Vulkan Video contre NVDEC et NVENC.** Vulkan Video est la seule interface ouverte où l'application alloue elle-même la mémoire du décodeur et de l'encodeur (images de référence, mémoire de session). Le pilote 620 l'offre sur la RTX 3050 : décodage H.264, HEVC, AV1, VP9 et encodage H.264, HEVC.

Mesure avec la construction officielle (`~/pfdev/off`, sans 0093 à 0097, les deux voies dans le même binaire), pic de la carte moins le repos, 2 passes identiques :

| Essai | CUDA | Vulkan |
|---|---|---|
| Décodage seul, Interstellar 4K HDR10, 6 s en `-re` | 462 Mo | **593 Mo** (+131) |
| Encodage seul, mire 1080p, 8 Mb/s | 153 Mo (`h264_nvenc`, 3 B) | **175 Mo** (+22, `h264_vulkan`) |

Vulkan part donc de 153 Mo plus haut. Y passer voudrait dire porter toute la chaîne (réduction, tons, encodeur) pour un gain qui reste à trouver. Modifier les bibliothèques fermées de Nvidia (`libnvcuvid`, `libnvidia-encode`) n'est ni permis par leur licence ni tenable d'une version du pilote à l'autre.

### Rendre la place de la carte quand on a de l'avance : 12 spectateurs sur 8 places (2026-12-06, nuit)

**L'idée.** Une conversion faite entièrement par la carte (décodage et encodage) n'a besoin de sa place qu'en travaillant. Avant, elle se mettait en pause à 60 s d'avance sur le lecteur, et gardait ses ~440 Mo de carte pendant la pause. Avec l'avance prise par la carte (au moins 1,9 fois le temps réel à 8 à la fois), une place ne sert qu'une partie du temps.

**Ce que fait le serveur maintenant** (`server/internal/transcoding/release.go`) :
- **Libérer :** à l'avance réglée (10 min par défaut, 2 à 30 min dans la gestion serveur), la conversion s'arrête après son dernier segment complet et rend sa place. Ses segments restent, et la playlist les garde sans fin.
- **Reprendre :** quand le lecteur n'est plus qu'à 40 % de cette avance, une nouvelle partie repart au même instant, avec la suite des numéros de segment. C'est le mécanisme de « Jamais de pause » : la playlist marque une discontinuité, et le lecteur continue sans rien demander.
- **Prêter :** la carte pleine, une conversion à 70 % ou plus de l'avance rend sa place tout de suite à qui en a besoin (une nouvelle lecture, un saut dans le film, une reprise), au lieu de la refuser. Une reprise passe avant une nouvelle lecture. Ces seuils ont changé après le banc long : voir plus bas.
- **Plafond :** 1,5 fois les places de la carte en tout, au travail ou arrêtées en avance, soit 12 pour 8 places.
- **Correction au passage :** une conversion terminée ne compte plus comme une place prise.
- **Hors du mécanisme :** le processeur, l'hybride, la télévision en direct et le mode à plusieurs cartes (ADR 0061) restent comme avant.

**Essai dans le vrai serveur** (portable, RTX 3050 de 4 Go, 8 places). FFmpeg de la série jusqu'à 0097, avance réglée au minimum (2 min) pour voir le cycle dans la durée de l'essai.
- **Les films :** Interstellar, Forrest, Heart et L'Odyssée, chacun refait 6 fois bout à bout sans réencoder (12 à 13 min).
- **Les clients :** `spectateurs.py` joue comme un vrai lecteur. Il lit en temps réel à partir du premier segment, garde 30 s d'avance téléchargée, envoie sa position toutes les 5 s et compte les attentes.

| Essai | Lectures | Attente | Premier segment | Carte au plus | Conversions sur la carte |
|---|---|---|---|---|---|
| 1 spectateur, Interstellar, 4 min | 1 | 0,0 s | 0,41 s | 463 Mo | 0,7 en moyenne |
| 12 spectateurs à 10 s d'écart, 6 min chacun | **12 sur 12** | **0,0 s** pour chacun | 0,35 à 0,59 s | 3 046 Mo | 8 au plus, 5,5 en moyenne |
| 13 à 10 s d'écart, 150 s | 12, **le 13ᵉ refusé (503)** | 0,0 s | 0,34 à 0,61 s | 3 023 Mo | 8 au plus, 6,6 en moyenne |
| 13 à 3 s d'écart, 150 s | 8, les 5 suivants refusés | 0,0 s | 0,42 à 0,73 s | 3 023 Mo | 8 au plus |

- **À 12 spectateurs**, le journal compte 39 places rendues (dont 9 prêtées) et 32 reprises (dont 5 sur une place prêtée). Aucune erreur de mémoire au journal du service.
- **Arrivés à 3 s d'écart**, les 8 places sont prises en 24 s. Aucune conversion n'a encore assez d'avance pour prêter la sienne : les suivants sont refusés, comme avant. Avec l'avance par défaut de 10 min, il faudrait 8 lectures lancées en moins de 10 min pour remplir la carte.
- **Le compteur d'attentes du client** marque 1 au départ pour chacun, de durée nulle : la première seconde avant que le tampon se remplisse.

**Banc long, nuit du 6 décembre (01 h 18 – 04 h 09).** Conditions :
- **La machine :** le portable sous Ubuntu en clé USB, avec la RTX 3050 de 4 Go (pilote 620) et le Ryzen 5 5600H. FFmpeg de la série jusqu'à 0097.
- **Les films :** les mêmes quatre, refaits 3 fois bout à bout sans réencoder, soit 36 à 39 min chacun.
- **Les clients :** `banc_long.py`, en 1080p H.264, 30 s de tampon, sa position envoyée toutes les 5 s. Chacun lit 20 min, et il en arrive un toutes les 30 s.
- **Les mesures :** `mesures.py` relève chaque seconde la puissance de la carte (`nvidia-smi`), l'énergie du paquet processeur (RAPL), le processeur occupé, la mémoire, les écritures du SSD (secteurs de `nvme0n1`) et la taille du dossier des conversions.
- **Entre deux essais :** le serveur est redémarré et le dossier des conversions vidé.

Au repos, serveur lancé et rien en lecture : carte 8,4 W, processeur 6,8 W et 3 % occupé, serveur 587 Mo.

| Essai | Servis | Attente | Carte, moy. | Carte, énergie | Processeur | SSD écrit | Dossier au plus | Serveur + FFmpeg (RSS) au plus | Parties par lecture |
|---|---|---|---|---|---|---|---|---|---|
| Serveur d'avant (pause à 60 s), 8 | 8 / 8 | 0 s | 33,2 W | 46,9 kJ | 10,6 W, 6 % | 14,2 Go | 9,5 Go | 4,2 Go | 1 |
| Nouveau, avance 10 min, 8 | 8 / 8 | 0 s | 47,9 W | 67,6 kJ | 11,6 W, 7,5 % | 18,9 Go | 13,7 Go | 4,3 Go | 1 |
| Nouveau, 10 min, 12 | **8 / 12** | 0 s | 48,0 W | 67,8 kJ | 11,6 W | 18,9 Go | 13,7 Go | 4,3 Go | 1 |
| Nouveau, 10 min, 12, pauses, sauts, arrêt | 8 / 12 | 0 s | 35,7 W ¹ | 64,2 kJ | 10,2 W | 18,9 Go | 10,2 Go | 4,3 Go | 1 ou 2 |
| Nouveau, 5 min, 12 | **9 / 12** | 0 s | 42,2 W ¹ | 64,7 kJ | 12,9 W, 9 % | 19,8 Go | 12,5 Go | 4,3 Go | 3 |
| Nouveau, 20 min, 12 | 8 / 12 | **5,4 s**, une fois, pour un seul | 53,2 W | 75,1 kJ | 12,2 W | 20,5 Go | 14,2 Go | 4,3 Go | 1 |

¹ Essai plus long (30 min avec les pauses, 25,5 min à 5 min d'avance) : la moyenne y compte plus de temps calme.

La mémoire de la carte plafonne à 3 023 Mo (3 183 Mo à 5 min d'avance). La mémoire du système réellement prise monte de 2,2 à 2,6 Go ; le RSS additionne les bibliothèques partagées de chaque FFmpeg.

**Ce que ça montre :**
- **Plus d'avance, moins de spectateurs.** Une conversion ne rend sa place qu'à l'avance réglée, et ne la prête qu'à 70 % de celle-ci. Or, à 8 sur la carte, chacune ne gagne que 0,56 min d'avance par minute regardée : elle convertit à 1,56 fois le temps réel (l'Interstellar a été rendu à 28 min 6 s de film après 18 min de lecture, avec 10 min 1 s d'avance). Les spectateurs 9 à 12, arrivés 4 à 5 min 30 après le premier, ont trouvé personne d'assez avancé : il faut ~2,5 min à 2 min d'avance réglée, ~6 min à 5 min, ~12,5 min à 10 min et ~25 min à 20 min. À 20 min, aucune place n'a été rendue dans les 20 min de lecture.
- **Le travail en avance coûte s'il est jeté.** À 8 spectateurs, le nouveau serveur convertit 28 min par lecture au lieu d'environ 21, faute de pause à 60 s. Cela fait +44 % d'énergie de carte et +33 % d'écritures en 20 min. Au-dessus du repos (8,4 W), la minute convertie coûte 0,21 kJ avant contre 0,25 kJ après : la carte tourne plus haut à 8 en plein travail. Ce surplus est perdu si le spectateur s'arrête avant la fin du film, et rendu s'il va au bout.
- **Le SSD** reçoit 1,35 à 1,45 fois la taille du dossier des conversions, soit environ 80 Mo par minute de film convertie à 8 à la fois.
- **Pauses, sauts et arrêt** (12 spectateurs, 10 min) :
  - une pause de 4 min et une de 7 min : la place est rendue puis reprise, 2 parties, 0 s d'attente ;
  - un saut de 15 min en avant : premier segment en 0,60 s ;
  - un saut de 6 min en arrière : 1,62 s ;
  - un arrêt au bout de 5 min : propre.
- **À 5 min d'avance :** 18 places rendues et 18 reprises, plus 2 prêtées et 1 reprise sur une place prêtée. 3 parties par lecture, et toujours 0 s d'attente.
- **L'attente de 5,4 s à 20 min** est arrivée sans aucune place rendue dans l'essai : elle ne vient pas du mécanisme. Elle reste à expliquer.
- **Le premier spectateur après un démarrage** attend 20,5 à 21,4 s à chaque essai. La détection des puces dure ~20 s après le lancement (sondes NVIDIA puis VAAPI, finies 20 s après le démarrage), et la première lecture l'attend. Les autres ont leur premier segment en 0,33 à 0,59 s. Cela ne touche que les lectures lancées dans les 20 premières secondes d'un serveur.

**Les raccords vérifiés image par image.** Une lecture seule, avance 2 min, une pause de 200 s, 10 min de lecture, tous les segments gardés. `verif_raccords.py` décode chaque partie (init et segments dans l'ordre) puis compare les instants des images de part et d'autre :
- 5 parties, segments 0 à 319 sans trou de numéro ;
- aucune erreur de décodage, aucun écart de plus de 100 ms entre deux images ;
- aux raccords 2, 3 et 4, la première image suit la dernière d'exactement une image (0,042 s à 23,976 i/s) ;
- **au premier raccord, l'écart est nul.** Les images se suivent bien (la 4 363ᵉ puis la 4 364ᵉ), mais la première partie était horodatée une image plus tard que les suivantes : +0,125 s contre +0,083 s. Seules les parties suivantes sont écrites avec `negative_cts_offsets`.
- **Correction essayée, puis retirée :** écrire la première partie avec `frag_discont+negative_cts_offsets`, comme les suivantes. Le même essai refait donne pire : la première partie démarre à +0,208 s, et le premier raccord recule de deux images (−0,083 s). Les raccords 2 à 4 restent à une image. Ce qui diffère, c'est le décalage que FFmpeg applique pour ne pas avoir d'instants négatifs. Il ne joue que dans la première partie ; les suivantes partent de leur décalage (`-output_ts_offset`) et n'en ont pas besoin. Le serveur garde donc l'ancienne écriture : au premier raccord, une image porte l'instant de la précédente.
- **Reste à faire :** aligner la première partie sur les suivantes, par exemple en donnant aux suivantes le même décalage d'image, mesuré dans la première. Puis vérifier dans Chrome (hls.js) et sur la TV que l'image en double ne gèle rien. Un trou de deux images figeait hls.js 3 s (2026-11-30).

**Changement après ce banc : prêter dès que c'est sûr, et le plus léger d'abord.** L'avance réglée ne sert plus qu'à rendre la place quand personne n'attend.
- **Prêter :** la carte pleine, une conversion à 84 s d'avance ou plus prête sa place à qui en a besoin, quel que soit le réglage (moins avec un réglage plus court, dans les tests).
- **Reprendre :** prêtée, elle reprend une place à 48 s de son lecteur. Ce sont les seuils de l'essai à 2 min, où 12 spectateurs sur 8 places n'ont jamais attendu.
- **Choisir qui prête :** parmi celles qui ont assez d'avance, la plus légère, c'est-à-dire la plus rapide sur la carte à ce moment, puisque toutes la partagent pareil. Un 1080p H.264 redémarre plus vite et refait son avance plus tôt qu'un 4K HEVC 10 bits. À vitesses égales à 10 % près, c'est la plus avancée qui prête.
- **Test :** `TestTheLightestLends`.

**Le même banc avec ce changement** (mêmes conditions, avance réglée 10 min) :

| Essai | Servis | Attente | Carte, moy. | Carte, énergie | Processeur | SSD écrit | Dossier au plus | Carte au plus | Parties par lecture |
|---|---|---|---|---|---|---|---|---|---|
| 12 spectateurs | **12 / 12** | **0 s** | 55,8 W | 85,6 kJ | 13,9 W, 10 % | 26,5 Go | 17,6 Go | 3 245 Mo | 1 à 10 |
| 12, pauses, sauts, arrêt | **12 / 12** | **0 s** | 51,4 W ¹ | 92,6 kJ | 12,9 W | 26,5 Go | 13,9 Go | 3 245 Mo | 1 à 8 |

¹ 30 min avec les pauses.

- **À 12 spectateurs :** 51 places prêtées et 47 reprises sur place prêtée, plus 8 rendues à 10 min d'avance et 6 reprises. Parties par film : Forrest 4, 10 et 9 ; Interstellar 9, 1 et 10 ; Heart 1, 9 et 1 ; L'Odyssée 1, 6 et 1. La vitesse sur la carte décide qui prête, pas le film en soi.
- **Avec les comportements :** 26 places prêtées et 22 reprises sur place prêtée.
  - pauses de 4 et 7 min : 0 s d'attente ;
  - saut de 15 min en avant : 0,62 s ;
  - saut de 6 min en arrière sur L'Odyssée : 2,23 s ;
  - les deux sauts du spectateur 10 : 0,69 s chacun ;
  - arrêt à 5 min : propre.
- **La mémoire :** 4,4 Go de RSS serveur + FFmpeg au plus, et 2,5 à 2,9 Go de mémoire système prise.

**Pas encore fait :** un plafond plus haut que 1,5 fois (à 12, la carte n'a travaillé que 5,5 places en moyenne) ; le mode à plusieurs cartes et puces (ADR 0061) ; l'attente de 5,4 s à 20 min ; la détection des puces avant la première lecture.

### Rendre la place avec plusieurs cartes : la RTX et la puce du processeur en une seule réserve (2026-12-06)

**L'idée.** En mode à plusieurs cartes (ADR 0061), chaque conversion est placée sur une carte. Jusqu'ici, rendre et prêter la place n'y marchait pas. Maintenant, toutes les lectures partagent les places de toutes les cartes : une conversion arrêtée en avance reprend sur n'importe quelle carte qui donne la même image.

**Ce que fait le serveur maintenant** (`server/internal/transcoding/release.go`, `release_pool.go`, `manager_chains.go`) :
- **Chaque carte garde ses places.** Une conversion placée sur une carte libère et prête sa place sur cette carte, comme avec une seule carte.
- **Reprendre sur une autre carte.** À la reprise, la conversion essaie d'abord sa propre carte, puis les autres. Sur chacune, une place libre d'abord, puis une place prêtée. Une autre carte n'est prise que si elle donne la même image : même taille, même débit, même codec, mêmes tons (HDR gardé ou ramené en SDR, même filtre, même crête), mêmes sous-titres incrustés.
- **Les tons restent sur la carte.** Une conversion dont la carte fait les tons ne reprend pas sur une carte qui les ferait sur le processeur.
- **Les numéros et les instants suivent.** La nouvelle partie part au même instant, avec la suite des numéros de segment, quelle que soit la carte.
- **Plafond commun.** Le total, en charges, ne dépasse pas 1,5 fois les places de toutes les cartes réunies. Une conversion qu'une seule carte sait faire est aussi limitée à 1,5 fois les places de cette carte.
- **Ordre de choix à l'arrivée.** Une place prêtée sur la carte qui donne la meilleure image passe avant une image moindre sur une autre carte. Avant cette correction, le spectateur suivant partait sur la puce en image moindre alors qu'une place pouvait être prêtée sur la RTX.
- **La gestion** montre la carte sur laquelle une lecture tourne maintenant.
- **Tests :** `release_pool_test.go` (7 tests, deux cartes factices). La fausse conversion des tests écrit maintenant tous ses segments complets avant de s'arrêter : les tests de `release_test.go` échouaient parfois sur une machine chargée.

**Les places de la RTX en mode à plusieurs cartes.** Le FFmpeg allégé compte 459 Mio par film 4K 10 bits. Sur un budget de 3 673 Mio, cela fait 8 places, soit 8 charges. La puce Vega du Ryzen 5 5600H en tient 3,5. Le plafond est donc d'environ (8 + 3,5) × 1,5 ≈ 17 charges. Les 5 places mesurées le 1ᵉʳ décembre dataient d'avant le FFmpeg allégé.

**Les films HDR10 passent aussi d'une carte à l'autre, à une condition : un FFmpeg avec Vulkan.** Le premier essai utilisait un FFmpeg du banc construit sans Vulkan (`--disable-vulkan`). La puce n'avait alors pas les tons sur la carte, et tous les films HDR10 partaient sur la seule RTX (`only_chain`). Seul Heart, en SDR, allait sur la puce. Avec le même FFmpeg reconstruit avec Vulkan, VAAPI et libdrm (`ffmpeg-93v`), les deux cartes annoncent `card_tones` et `card_tones_dovi`, et les quatre films vont sur l'une comme sur l'autre.

**Banc sur le portable.** Conditions :
- **La machine :** Ubuntu installé sur le SSD, RTX 3050 de 4 Go (pilote 620.73.04), puce Vega du Ryzen 5 5600H (`renderD129`), 12 fils, 22 Go de mémoire.
- **Le serveur :** cette branche, avec le placement `{"all_cards":true,"reserve":true,"processor":false}` : toutes les cartes, rien sur le processeur. Décodage hybride coupé, avance réglée à 10 min. La préférence par défaut met la puce en premier.
- **FFmpeg :** `ffmpeg-93v`, la série jusqu'à 0093 avec Vulkan.
- **Les films :** Interstellar, Forrest, Heart et L'Odyssée, refaits 3 fois bout à bout sans réencoder (36 à 39 min).
- **Les clients :** `banc_long.py`, en 1080p H.264, un toutes les 30 s, 20 min chacun. Il y a 10 comptes, deux spectateurs par compte au plus.
- **Les mesures :** `mesures.py`, comme plus haut, plus `igpu.py` pour la puce (taux d'occupation et mémoire GTT, chaque seconde). Au repos, la GTT de la puce est de 737 à 741 Mo.
- **Comparaison :** la RTX seule avec le même banc, plus haut (« 12 spectateurs » après le changement).

| Essai | Servis | Attente | Carte, moy. | Carte, énergie | Processeur | Puce, occupée moy. / max | SSD écrit | Dossier au plus | Carte au plus | Parties par lecture |
|---|---|---|---|---|---|---|---|---|---|---|
| RTX seule, 12 | 12 / 12 | 0 s | 55,8 W | 85,6 kJ | 13,9 W | — | 26,5 Go | 17,6 Go | 3 245 Mo | 1 à 10 |
| Deux cartes, 12 | **12 / 12** | 1,4 s, une fois, pour un seul | 46,5 W | 71,4 kJ | 20,0 W, 13 % | 29 % / 42 % | 27,8 Go | 18,8 Go | 3 042 Mo | 1 |
| Deux cartes, 16 | **16 / 16** | 4,0 s en tout, 1,0 s au plus par spectateur | 50,9 W | 84,2 kJ | 21,3 W, 16 % | 29 % / 38 % | 33,7 Go | 21,2 Go | 3 534 Mo | 1 à 8 |
| Deux cartes, 20 | 18 / 20 jusqu'au bout ² | **156 s** en tout pour 7 des 18, 55,5 s au plus | 37,9 W ³ | 105,2 kJ ³ | 15,5 W, 12 % ³ | 18 % / 49 % ³ | 39,0 Go | 23,5 Go | 3 534 Mo | 1 à 7 |

² Les 20 ont démarré. Deux reprises ont échoué, voir plus bas.
³ Mesuré sur 2 775 s, dont environ 16 min de fin presque à vide (les deux lectures bloquées, sans FFmpeg). Sans cette fin, la carte a pris environ 97 kJ, estimés avec ses 8,4 W au repos.

- **À 12 :** 8 lectures sur la RTX, 4 sur la puce, toutes à leur place préférée. Aucune place prêtée : il y en avait assez. 8 places rendues à 10 min d'avance, aucune reprise dans les 20 min. Premier segment en 0,38 à 0,69 s, une fois 1,59 s. Au plus 12 FFmpeg, 8,75 en moyenne. RSS serveur + FFmpeg 4,8 Go, mémoire système prise 4,4 Go. GTT de la puce 3 175 Mo au plus. La carte dépense 9 W de moins que seule pour 12 lectures, mais le processeur 6 W de plus : la puce et son décodage comptent dans le paquet. En énergie, 14,2 kJ de moins à la carte ; le paquet en prend 30,7 kJ.
- **À 16 :** 7 lectures sur la puce, 8 sur la RTX à leur place préférée, 1 sur la RTX parce que la puce était pleine (`best_chain_full`). 14 places rendues à 10 min d'avance et 22 prêtées. Reprises : 14 de la RTX sur la RTX (place prêtée), 2 de la RTX sur la RTX (place libre), **4 de la puce vers la RTX** et **1 de la RTX vers la puce**, sur place prêtée. Premier segment en 0,39 à 1,47 s. Au plus 13 FFmpeg, 9,6 en moyenne. RSS 5,5 Go, mémoire système 4,6 Go.
- **De 12 à 16 spectateurs,** le SSD reçoit 5,9 Go de plus, environ 1,5 Go par spectateur, et la carte 12,8 kJ de plus.
- **À 20 :** les deux cartes ne suivent plus tout le monde.
  - 18 lectures vont au bout de leurs 20 min. 7 attendent, 156 s en tout. Les plus longues attentes touchent L'Odyssée : 55,5 s, 34,5 s et 26,7 s (spectateurs 4, 16 et 8), puis Interstellar 28,4 s.
  - Le journal compte 7 fois « aucune place sur aucune carte » pour une reprise, à 19 à 24 s du lecteur.
  - Places : 2 rendues à 10 min d'avance, 49 prêtées. Reprises : 27 de la RTX sur la RTX et 3 de la puce sur la puce, sur place prêtée ; 7 de la puce vers la RTX et 4 de la RTX vers la puce, sur place prêtée ; 2 de la RTX sur la RTX et 2 de la RTX vers la puce, sur place libre.
  - Premier segment en 0,39 à 1,44 s, puis 3,32 s et 4,54 s pour deux arrivées tardives. Au plus 13 FFmpeg. RSS 5,5 Go, mémoire système 5,4 Go, GTT de la puce 3 642 Mo au plus.
  - Raccords de la lecture 1 (4 parties), lus dans les fichiers : −0,013 s au premier, exacts aux deux autres.
- **Deux reprises échouées à 20, et deux lectures bloquées.** À 12 h 25, deux reprises sur la puce s'arrêtent net : `pthread_create() failed: Resource temporarily unavailable`. Le bac à sable des modules limite les tâches de **tout le compte** à 2 048 (`RLIMIT_NPROC`, `maxAccountTasks`). Sur le portable, le serveur tourne sous le compte de la session de bureau, qui en utilise déjà ~1 650 sans aucune lecture. Avec un compte dédié, comme dans une vraie installation, cette limite est loin. Mais le serveur ne réessaie pas une reprise échouée : la lecture est marquée finie en erreur, et sa playlist s'arrête là, au milieu du film. Le client du banc attendait sans fin ; j'ai arrêté ces deux lectures depuis la gestion au bout de 30 min.

**Les raccords entre cartes, lus dans les fichiers.** `verif_raccords.py` passe par le démuxeur de FFmpeg, qui ne lit pas les instants comme un lecteur. Une sonde de test (`fmp4_probe_test.go`, lancée avec `PF_FMP4_DIR`) lit les instants dans les boîtes des segments (`tfdt`, `trun`, durées par défaut de `trex` et `tfhd`), comme le font les navigateurs et ExoPlayer. Ce qu'elle montre :
- **Les instants de décodage se suivent exactement à chaque raccord,** quelle que soit la carte : chaque partie part de son décalage.
- **NVENC, première partie :** la première image montrée arrive 3 images après le début (+0,125 s à 23,976 i/s).
- **NVENC, parties suivantes,** écrites avec `negative_cts_offsets` : elles commencent exactement à leur place dans la playlist. FFmpeg les montre 2 images plus tard (0,083 s) que ce que disent les fichiers. Le « +0,083 s » noté plus haut vient de là.
- **VAAPI (la puce) :** chaque partie commence à 0, à sa place.
- **Passer d'une carte à l'autre :** la lecture 0 de l'essai à 16 est passée de la puce (partie 0) à la RTX (parties 1 à 3). Dans les fichiers, ce raccord se recouvre de 0,013 s, à l'affichage comme au décodage. Les autres raccords sont exacts. `verif_raccords.py` y voyait +0,112 s.
- **Deux essais forcés** (avance 2 min, une carte limitée à 1 place, 2 spectateurs, 10 min) : de la puce vers la RTX, premier raccord à −0,013 s, puis 0. De la RTX vers la puce, avec le binaire corrigé ci-dessous : un trou de 0,125 s au décodage au premier raccord, puis 0.
- **Correction essayée, puis retirée.** D'après la vue de FFmpeg, j'avais décalé les parties suivantes de l'écart mesuré dans la première. Dans les fichiers, cela ouvrait un trou de 0,125 s dans les instants de décodage. Les deux commits sont dans l'histoire (b6a043f8, retiré par 9dbff606).

**Pendant les tests :** `TestSoftwareEncoderIsTimedHere` a échoué une fois sur la tour, chargée par les essais de carte d'une autre session. Ce test mesure le temps d'un encodage sur le processeur et dépend de la charge de la machine.

**Suite, le même jour (portable, serveur sur 0.0.0.0:8099, ffmpeg-93v, puce limitée à 1 place, processeur hors réserve, avance 2 min) :**
- **Une reprise qui échoue est réessayée** (fa9cbc6c) : 3 essais, à 2 s puis 4 s d'écart, sur la carte qui a de la place. Une conversion qui s'arrête seule avant la fin repart de son dernier segment. Une partie qui a tourné plus d'une minute remet son compte à zéro. Tests : `TestPartTriesAgain`, `TestPartGivesUp`, `TestPartDiedStartsAgain`.
- **La première partie commence à 0** (4aa09e2b) : `-avoid_negative_ts disabled`, et pour un son converti `aresample=async=1:first_pts=1024` (le retard d'amorce de l'AAC). Dans les fichiers, la première image et le son de la première partie partent de 0, comme les parties suivantes. Le décalage de NVENC vient de ses images B : 3 images avec p4, 1 avec p3.
- **Le son copié après un saut ou une reprise** (3d459050) : `-copypriorss:a 0`. Avant, il commençait à l'image clé d'avant la coupe : 5 s de son en double au raccord (Forrest, AAC copié). Sur la TV, le lecteur remettait son son à zéro et l'image restait figée 5 s. Après : le son copié se raccorde à 0,001 s près dans les fichiers.
- **Au-delà de 16 : la part de chaque carte suit sa vitesse** (3120f0d0). Quand une carte est pleine, le serveur mesure la vitesse que gardent ses conversions (moyenne glissante, après 20 s). La réserve compte chaque place pour cette vitesse, entre 1 et 1,5 (`TestPooledShareFollowsSpeed`). Au-delà, la règle d'avant reste : le processeur, ou 503. **Pas encore mesuré à 18 et 20 spectateurs.**
- **`verif_raccords2.py`** lit les instants dans les boîtes, comme la sonde de test. Les images se raccordent exactement, et la première partie part de 0.
- **Le son converti** (Interstellar, DTS vers AAC) a un trou de 0,102 s à chaque raccord : le son d'une partie s'arrête 0,12 s avant son image. Ce défaut existait avant ce travail ; corrigé plus bas (b610fe39).
- **Sur la TV** (Media3, son en tunnel, appli de débogage, Forrest en 1080p) :
  - ExoPlayer signale un saut de son à chaque raccord : `UnexpectedDiscontinuityException`, de 0,216 à 0,322 s. Cela arrive aussi quand la reprise retombe sur la même carte.
  - Ce que voit le propriétaire : un décalage entre le son et l'image dès le début, moindre après un raccord ; une image figée à la reprise, un retour en arrière vers 4 min 26 s, puis une longue image figée.
  - Dans les fichiers, les raccords sont exacts. C'est donc le lecteur de la TV qui recale ses instants à chaque discontinuité HLS. **Expliqué et corrigé juste après.**

**Les raccords sur la TV : pourquoi Media3 recalait le son, et la correction** (b610fe39, même jour, portable, serveur sur 0.0.0.0:8099, `ffmpeg-93`, RTX seule, avance 2 min) :
- **Comment Media3 1.11 place les instants.** À chaque séquence de discontinuité, un `TimestampAdjuster` : décalage = début du segment dans la playlist − instant de présentation du premier échantillon lu (ordre du `mdat` : l'image d'abord chez FFmpeg). Le son et l'image d'une partie reçoivent le même décalage. Le récepteur de son (`DefaultAudioSink`) compte ses trames : un écart de plus de 200 ms avec les instants donne `UnexpectedDiscontinuityException` et un recalage ; un écart plus petit est avalé sans bruit, et décale le son de l'image d'autant, écart après écart.
- **`exomap.py`** (lu par le même lecteur de boîtes que la sonde) rejoue ce calcul sur une playlist et ses segments. Il n'a pas besoin de la TV.
- **Deux défauts dans les fichiers, que la sonde ne montrait pas** (elle ne regardait que l'image) :
  - **Première partie avec un son copié** (Forrest, AAC) : 4aa09e2b ne la mettait à zéro qu'avec un son converti. L'image partait à 0,125 s (images B de NVENC), le son à 0. Media3 ramène toute la partie de −0,125 s ; la suivante, exacte, ne l'est pas. Au premier raccord, le son saute de +0,107 s (et, dès le début, l'image vient 0,125 s après le son).
  - **Le son d'une partie arrêtée finit avant son image.** Le multiplexeur range les paquets par instant de décodage ; l'image clé qui ouvre le segment suivant a un instant de décodage 3 images plus tôt que son affichage. Le son de ces 0,125 s part donc dans le segment suivant, qui n'est jamais gardé : un trou de 0,107 à 0,128 s à chaque raccord (et 0,102 s pour le son converti, amorce de l'AAC déduite).
  - Additionnés, ils font les 0,216 à 0,322 s vus sur la TV.
- **La correction :**
  - La première partie part de zéro aussi avec un son copié : `-avoid_negative_ts disabled`, `negative_cts_offsets`, et `-copypriorss:a 0` pour jeter le son d'avant zéro.
  - Le serveur lit où finit le son du dernier segment gardé (`fmp4.go`, `Part.SoundEnd`). La partie suivante reprend son son là : copié, `-copypriorss:a 1 -bsf:a noise=drop=lt(pts*tb\,d)` (le filtre voit les instants comptés depuis le saut, `drop` existe depuis FFmpeg 5.0) ; converti, `aresample=async=1:first_pts=1024+d×48000`, soit du silence jusqu'à l'image, amorce comprise.
  - Tests : `TestSoundFollowsThePreviousPart`, `TestKeptSoundEnd`, `TestFirstPartStartsAtZero` (son copié).

| Essai (lecture de 3 parties, deux raccords) | 1ᵉʳ raccord, son au lecteur | 2ᵉ raccord, son au lecteur | Images aux raccords |
|---|---|---|---|
| Avant, Forrest 1080p H.264, AAC copié | +0,107 s | +0,128 s | exactes au lecteur |
| Après, même film | −0,0003 s | +0,0001 s | exactes |
| Après, Interstellar, DTS converti en AAC | 0,000 s | 0,000 s | exactes |

  Les 0,3 ms qui restent viennent des instants du Matroska, arrondis à la milliseconde : c'est bien la trame suivante (une trame doublée ou perdue ferait 21 ms). Le son converti a désormais environ 0,12 s de silence à chaque raccord au lieu d'un trou : FFmpeg coupe le son décodé au début de l'image. Le reprendre au vrai son demanderait de décoder le son depuis plus tôt.
- **Le film « long » du banc fausse les essais sur la TV.** Forrest « long » colle 6 fois l'extrait de 128,877 s sans réencoder. À chaque soudure (2 min 09, 4 min 18, 6 min 27, 8 min 35, 10 min 44) :
  - le son a un trou de 0,216 s (une trame AAC étirée à 237 ms dans les fichiers convertis) : Media3 le signale (0,216 s à 8 min 35, sans raccord tout près) ;
  - l'extrait commence par des images qui renvoient à des images coupées (« Could not find ref with POC ») : l'image reste figée 10,3 à 10,6 s, jusqu'à l'image clé suivante, pendant que le son continue. FFmpeg le montre en décodant le fichier source lui-même (`freezedetect`).
  - Le « retour en arrière vers 4 min 26 » et l'image figée que voyait le propriétaire, c'est cette soudure : le film recommence à son début.
- **Un film propre pour les raccords :** `raccords-propre.mkv`, l'extrait lu 6 fois (`-stream_loop 5`) et réencodé une fois (HEVC Main 10 NVENC 18 Mb/s, HDR10 signalé, son en AAC 5.1 continu). 3 min 22 s sur la RTX. Aucune image figée à la soudure de 4 min 18.
- **Sur la TV** (appli de débogage, son en tunnel, qualité 1080p, sortie HEVC NVENC, AAC copié) :
  - Forrest « long » avec le serveur corrigé, repris à 6 min 28 : une seule `UnexpectedDiscontinuityException` (0,216 s), à la soudure de 8 min 35, avant tout raccord.
  - Le même film, son réencodé sans trou (`raccords-continu.mkv`, image copiée) : 5 raccords passés (4 min 04, 6 min 02, 7 min 52, 9 min 50, 11 min 46), aucune erreur de son, position régulière. Les fichiers convertis n'ont aucune image tenue plus d'une image ; les 6 segments d'init sont identiques à l'octet. Mais le propriétaire voit toujours l'image figée quelques secondes vers 4 min 30 : `freezedetect` trouve 10,3 s d'image figée à chaque soudure (129,0 s, 257,9 s…), déjà dans la source.
  - `raccords-propre.mkv`, du début à la fin (12 min 53) : 5 raccords (3 min 56, 6 min 00, 7 min 58, 9 min 48, 11 min 46), aucune `UnexpectedDiscontinuityException`, aucun retard mesurable aux raccords (position rapportée toutes les 10 s, relevée toutes les 5 s).
  - Dans chacune des deux lectures sans soudure, la position a pris une fois environ 4,5 s de retard, loin des raccords : vers 5 min 35 (au moment où la conversion rendait sa place) et vers 9 min 15 (quand elle repartait). **Cause non trouvée** ; ce qu'a vu le propriétaire à ces moments n'est pas noté.
- **« C'était mieux avant » : main, la branche d'avant et la correction, mêmes conditions.** Portable, `raccords-propre.mkv`, lecture web 1080p H.264 (`capture.py` : pause de 150 s après 60 s de lecture, puis une autre après 150 s), avance 2 min, une RTX ; position du son et de l'image au raccord rejouée comme Media3 (`exomap.py`) :

  | Version | Écart du son aux raccords (vu par le lecteur) | Premier segment (1er essai · 3 suivants) |
  |---|---|---|
  | main | **−1,898 s** et **−1,835 s** : le son copié repart à l'image clé d'avant, Media3 resynchronise et l'image fige | 1,88 · 0,34–0,43 s |
  | `claude/affectionate-almeida-8c1e71` | +0,0425 s et +0,0428 s (désynchronisation légère, cumulée) | 1,88 · 0,36–0,43 s |
  | correction (b610fe39) | +0,0008 s et +0,00008 s ; image exacte | 1,88–1,89 · 0,35–0,43 s |

  - main n'était pas meilleure aux raccords, elle en faisait moins (avance 10 min, une carte, pas de place rendue). Chaque raccord y est pire.
  - Le premier segment met le même temps partout. Les 7,30 s mesurées une fois avec la correction venaient d'un démarrage à froid (film juste écrit, premier essai du serveur) ; 4 démarrages par version, dans l'ordre correction · main · branche · correction, ne le reproduisent pas.
- **Les films en DTS-HD ne se lisent pas sur la TV de débogage.** Le décodeur de son FFmpeg tourne dans `IsolatedAudioService`, et le processus isolé plante dans `ProtoFlixApp.onCreate` (NPE dans `getSharedPreferences`). Avant ce plantage, le lancement perd ~18 s sur 3 essais de lecture directe.
- **Chrome :** la vérification d'un changement de carte n'est pas finie (la lecture a été mise en pause avant le raccord).
- **Plusieurs cartes Nvidia :** impossible à essayer sur ce portable (une seule RTX).
- **À la fusion :** la session des bancs de la 1080 ajoute `MaxPlaybacks` (11 pour une Pascal 8 places, commit 1191ab79). Cela recoupe la part par carte d'ici.

**L'Odyssée HDR10 sur Zetta** (fin de l'A/B du filtre de tons, plus bas, mêmes conditions) :

| Variante | Durée (3 passes) |
|---|---|
| Binaire actuel | 49,13 · 48,82 · 48,86 s |
| SSE4.1, yuv420p puis conversion | 48,76 · 48,92 · 48,87 s |
| **SSE4.1, NV12 direct** | **48,77 · 48,53 · 48,87 s** |
| AVX, NV12 direct | 50,78 · 51,00 · 50,55 s |

Sur ce film, le NV12 direct ne gagne que 0,3 % : l'image y coûte surtout au décodeur. L'AVX perd 4 %, comme sur les deux autres films.

### Plusieurs cartes : la réserve de l'iGPU vérifiée sur la vraie TV (2026-12-10)

Conditions :
- Portable sous Ubuntu installé : l'iGPU Vega est maintenant `renderD128`, plus `renderD129`.
- Serveur de `main` (603ccba0), FFmpeg officiel (celui de la session des modes, copié en `~/pfdev/ff-officiel`).
- Toutes les cartes, iGPU limité à 1 place, processeur hors réserve.
- TV de référence avec une copie de l'appli de débogage sous un autre nom (`dev.protoflix.tv.banc`, construit sans le committer), qualité 1080p.

| Étape | Où | Raison du placement |
|---|---|---|
| Spectateur du banc, Heart 4K SDR → 1080p H.264 | iGPU (`h264_vaapi`) | `preferred` ; l'iGPU est plein (1/1) |
| TV, Odyssée 4K HDR10 en qualité Originale | lecture directe, aucune conversion | — |
| TV, Odyssée 4K HDR10 en 1080p | **RTX**, `hevc_nvenc`, HDR10 gardé, ×2,8 | `best_chain_full` |

- **La TV HDR qui arrive quand l'iGPU est plein trouve la RTX**, et garde son HDR.
- **Une TV HDR ne passe par cette réserve que si elle demande moins que l'original** (qualité, débit) ou si un flux ne lui convient pas. Sinon elle lit le fichier tel quel.
- **Notre FFmpeg de banc (`ffmpeg-93`) n'a pas x265.** Le serveur s'en sert pour fabriquer l'échantillon HDR10 de son essai « garder le HDR ». Sans lui, aucune carte ne garde le HDR10, et Odyssée était ramenée en SDR (`hdr_tone_mapped`, RTX en `only_chain`). C'est un artefact du banc : le FFmpeg officiel a x265, et les deux cartes y gardent le HDR10.
- **À regarder :** la raison `best_chain_full` dit que l'image de la RTX est moindre que celle de la chaîne pleine. Ici, les deux gardent le HDR10 en 1080p HEVC. Soit la note d'image (`gradeOf`) les sépare sur un point que le journal ne montre pas, soit la raison est mal nommée. Le placement, lui, est le bon.

### Banc complet, moitié ProtoFlix : le portable sert, la TV regarde (2026-12-10)

Conditions :
- serveur `main` 603ccba0 sur le portable Ubuntu (Ryzen, iGPU Vega `renderD128` + RTX 3050 portable, pilote 620.73.04), FFmpeg officiel du bundle ;
- mode plusieurs cartes : toutes les cartes, Vega limitée à 1 conversion, réserve, pas de processeur ;
- TV de référence (KONKA HYUNDAI 4K, Realtek, Android 14) en Ethernet, app TV en build release (`dev.protoflix.tv.bancrel`, signée de test) ;
- film `Odyssée` 4K HDR10 HEVC Main 10 18 Mb/s + AAC 5.1. T0 : la date de la TV juste avant la touche Lecture, depuis la page du titre ;
- « première image » : `OMX_EventOnFirstTunnelFrameReady`. « Lecture » : `[tunnel] resume` du son.

| Cas | Première image | Lecture |
|---|---|---|
| Tel quel, qualité Originale | 0,95–0,99 s (1,25 s une fois) | 2,56 / 2,91 s |
| Converti en 1080p, RTX endormie | 2,84–3,04 s | 3,86–3,93 s |
| Converti en 1080p, RTX éveillée | 1,09–1,45 s | 1,84–2,52 s |
| Converti en 1080p, iGPU en H.264 | pas de marqueur | 3,11–3,43 s |

Démarrage à froid de l'app release : TotalTime 1 581 ms.

Après la sortie du lecteur, la session de la TV garde sa place de conversion un moment : un film lancé juste après peut partir sur l'autre carte.

**Le HEVC de la Vega ne montre jamais d'image sur cette TV.** Le décodeur Realtek accepte la configuration, puis ne sort aucune image : le son joue seul sous le rideau. C'est vrai en 8 et en 10 bits, et même en fichier lu tel quel. Le HEVC de la RTX passe.
- Corrigé côté app (ba303839) : la surveillance « pas d'image » couvre aussi les conversions. Le codec de sortie quitte la déclaration et le serveur convertit en H.264. L'image arrive 14,4 à 14,7 s après le début.
- L'apprentissage par appareil est à faire : demande du propriétaire du 2026-12-10.

**Raccords sur 10 minutes**, même film propre de 752 s (sans les sauts du ré-encodage), qualité 1080p, avance réglée à 2 min pour forcer les raccords :
- 5 places rendues (« far ahead ») et 5 reprises (« came near ») sur la RTX ;
- position du lecteur relevée toutes les 5 s par l'admin (l'app l'envoie toutes les 10 s) : 577,5 s de film en 580,6 s, les 3 s perdues toutes au démarrage (l'image H.264 après le refus du HEVC Vega) ;
- dans le logcat de la TV après le démarrage : aucune pause ni reprise du son, aucune `Discontinuity`, `Audio sink error`, `ExoPlaybackException`, `PlaylistStuck` ou `PlaylistReset`.
- Les sauts de son et les images figées aux raccords (corrigés en b610fe39) ne reviennent pas.

Non mesuré : le décalage son-image (il faut filmer flash et bip avec le téléphone).

### Banc complet, moitié Jellyfin : même portable, même TV (2026-12-10)

Conditions :
- Jellyfin 12.4.0, image officielle `jellyfin/jellyfin:12.4.20261026-211555` (sha256:fea863d0cd9e…), Docker 29.1.3 sur le portable, limitée à 10 processeurs (sur 12) et 6 Go ;
- la RTX donnée au conteneur par ses périphériques et les bibliothèques du pilote 620.73.04 (sans le kit Nvidia), la Vega par `/dev/dri` ;
- les mêmes films, en lecture seule ;
- réglages : accélération NVENC (Jellyfin n'en prend qu'une), encodage matériel, HEVC permis, décodage matériel de h264/hevc/mpeg2/vc1/vp8/vp9/av1, HEVC et VP9 10 bits décodés par la carte, décodeur NVDEC amélioré, conversion des tons (bt2390) ; le reste par défaut (préréglage `auto`, pas de bridage, segments gardés) ;
- TV : l'app Jellyfin pour Android TV 0.20.2 du propriétaire, ce serveur ajouté à côté des siens, connecté par Quick Connect ;
- conversion forcée sans toucher l'app : le réseau local du serveur est réglé sur une autre plage, la TV est donc « distante », avec une limite de 12 Mb/s (le débit que ProtoFlix donnait) ;
- lancement par la commande « lire » du serveur à l'app (PlayNow), T0 : la date de la TV juste avant.

Jellyfin ne tunnelise pas l'image. Ses repères ne sont donc pas ceux de ProtoFlix :
- « première image » : `frame-info` du décodeur, la première image décodée ;
- « lecture » : la première écriture du son dans la sortie `deep-buffer`.

| Cas | Jellyfin : première image | Jellyfin : lecture | ProtoFlix : première image | ProtoFlix : lecture |
|---|---|---|---|---|
| Tel quel (Odyssée 4K HDR10) | 0,88–1,06 s | 1,01–1,14 s | 0,95–0,99 s | 2,56 / 2,91 s |
| Converti en 1080p, RTX éveillée | 3,18–3,98 s | 3,30–4,10 s | 1,09–1,45 s | 1,84–2,52 s |
| Converti en 1080p, RTX endormie | 3,78–3,90 s | 3,87–4,08 s | 2,84–3,04 s | 3,86–3,93 s |

- La première conversion de Jellyfin après un redémarrage du conteneur a mis 9,19 s (lecture 9,38 s). Elle est écartée du tableau.
- Ce que Jellyfin convertit : HEVC Main **8 bits**, la HDR ramenée en SDR (`tonemap_cuda`, bt2390), NVENC préréglage p1, AQ spatiale, 11,68 Mb/s, segments HLS de 3 s en MPEG-TS. ProtoFlix garde la HDR10 (HEVC Main 10).
- Tel quel, la première image arrive au même moment dans les deux. Le son de ProtoFlix part 1,5 à 1,8 s plus tard, mais ses repères (son tunnelisé) ne sont pas ceux de Jellyfin. Il faut le confirmer en filmant flash et bip avant d'en tirer une conclusion.

**Sur 10 minutes, converti en 1080p** (le film propre de 752 s) :
- une seule attente, au démarrage ;
- 645 s de film en 648 s ;
- aucune erreur de lecture dans le logcat.

Jellyfin convertit tout le film d'un trait (environ 400 images/s, pas de bridage), donc il n'y a jamais de raccord. En contrepartie, la carte est prise pour tout le film d'un coup : environ 45 s à pleine charge.

### Ce que la TV ne montre pas, appris (ADR 0065, 2026-12-10)

**Conditions.** Portable : serveur de la branche (migration 68) et placement « toutes les cartes », avec la Vega en premier (1 place) et la RTX en réserve. TV de référence : application `bancrel`, en compilation release. Film `propre-odyssee-raccords`, HEVC 10 bits HDR10, en 1080p converti. Le temps compte depuis le lien `protoflix://play`, le film étant lancé 4 s plus tard. La première image est `OMX_EventOnFirstTunnelFrameReady`, et le codec est lu dans `configure tunnel`.

**Nouveau seuil.** L'application attend 3 s de film en main pendant 4 s sans image, au lieu de 12 s depuis le début.

**Première visite, une fois le refus effacé.** Le serveur place la Vega, qui envoie du HEVC 10 bits.

| Essai | Signalé | Placé sur la RTX | Première image (HEVC) |
|---|---|---|---|
| 1 | 6,18 s | 6,73 s | 8,27 s |
| 2 | 6,18 s | 7,71 s | 9,31 s |

Avant cette correction, il fallait 14,4 à 14,7 s et l'image revenait en H.264.

**Visite suivante.** La RTX est placée d'emblée, en HEVC (`codec=2`), et la première image arrive à **1,72 s**.

Le premier essai sur la TV a révélé un défaut. La surveillance se déclenchait de nouveau 0,5 s plus tard, avant que la nouvelle session n'arrive. Ce second signalement retirait le HEVC, et l'image revenait en H.264. La correction : un seul signalement par session (`noPictureIsSaidOncePerSession`).

### Idée du pool par morceaux : ce que coûte un morceau, mesuré (2026-12-10)

Conditions :
- Portable sous Ubuntu, au repos ; serveur ProtoFlix arrêté, la session des modes ne mesurait pas.
- RTX 3050, `ffmpeg-93`, arguments NVENC H.264 du serveur (`nvidia.go`) : décodage et mise à l'échelle sur la carte, 4K vers 1920 × 800.
- Chaque film de 2 min encodé d'une traite, puis en 4 morceaux de 30 s (`-ss` exact, un processus par morceau). Des morceaux de 30 s sont le pire cas ; l'idée en prévoit de 1 à 2 min.
- Scripts : `~/pfdev/banc/morceaux.sh`, `rescore.sh`, `raccords_qualite.py`.
- Note : SSIM en dB contre la source ramenée à 1920 × 800 (bicubique, sans perte). Les images sont appariées par leur rang (`setpts=N`) : par leurs instants, l'appariement glissait d'une image par endroits (MKV en ms contre MP4), et faussait le premier passage de ±2 à 4 dB.

**Le temps perdu au démarrage :**

| Film, débit | D'une traite | 4 morceaux (somme) |
|---|---|---|
| Heart 4K SDR, 12 Mb/s p3 | 7,10 s | 6,99 s |
| Heart 4K SDR, 4 Mb/s p4 | 7,32 s | 7,32 s |
| Parfaits 1080p H.264, 4 Mb/s p4 | 7,25 s | 6,92 s |

- Aucun débit perdu mesurable : l'encodage va à ×17 environ.
- Le délai d'un morceau qui démarre, de `-ss 60` à la première image : 0,53 à 0,55 s sur la RTX éveillée (5 essais), 2,2 s si elle dormait. 2 s de film : 0,58 à 0,64 s sur la RTX, 0,74 s sur la Vega (6 essais chacune).

**L'image aux raccords** : 9 raccords. Dans les 2 s qui suivent, chaque morceau est comparé à l'encodage d'une traite, sur les mêmes images.

| Film, débit | Raccord 1 | Raccord 2 | Raccord 3 | Pire image (morceau / d'une traite) |
|---|---|---|---|---|
| Heart, 12 Mb/s | −0,13 dB | +0,05 dB | −0,15 dB | 16,57 / 17,16 dB |
| Heart, 4 Mb/s | +0,62 dB | −0,01 dB | −0,45 dB | 16,97 / 18,19 dB |
| Parfaits, 4 Mb/s | −0,23 dB | −0,74 dB | −0,54 dB | 17,99 / 18,84 dB |

- **Après ces 2 s, les morceaux valent l'encodage d'une traite** (−0,02 à +0,09 dB).
- **La taille ne bouge pas** (moins de 0,6 % d'écart).
- Le contrôle de débit repart de zéro à chaque morceau. Cela coûte 0,2 dB en moyenne dans les 2 premières secondes, et jusqu'à 1,2 dB sur la pire image.

**Les raccords exacts** : c'est le même mécanisme que les parties d'aujourd'hui, réglé le 2026-12-06 (b610fe39). L'image se raccorde exactement, le son à 0,001 s près, et Media3 sur la TV ne recale plus rien.

**Décision : non, pas de pool par morceaux pour l'instant.**
- Il ne donne aucun débit de plus. Sur une chaîne limitée par son débit, rendre et prêter la place n'ajoute personne : le N100 plafonne à 6 sur 12 (session des modes, 2026-12-10).
- Là où le partage aide, le mode plusieurs cartes le fait déjà, chaîne par chaîne, selon le verdict du banc rapide : RTX +4 spectateurs, Vega aucun ; 12 sans attente sur le portable.
- Il ajouterait un raccord par minute de film à chaque spectateur. Chacun abîme un peu l'image, et chacun est un risque chez les lecteurs (le 2026-12-06, il a fallu une correction pour que la TV passe les raccords sans saut).
- On y reviendrait si une machine à plusieurs cartes montre que rendre et prêter la place laisse des spectateurs attendre, alors que les cartes ensemble auraient le débit.

### Le filtre de tons écrit le NV12 lui-même, et la voie AVX abandonnée (Zetta, 2026-12-05)

Sur les machines sans décodeur matériel, la chaîne hybride du serveur se termine par `tonemap_protoflix,format=nv12,hwupload`. Le filtre ne sortait que du yuv420p, si bien que FFmpeg ajoutait une conversion vers NV12 : une passe de plus sur toute l'image.

**Le filtre sort maintenant aussi du NV12.** U et V sont entrelacés au moment de l'écriture, d'un seul mélange par bloc. Rien à changer côté serveur : le format est négocié.

**Les mêmes images au bit près** que le yuv420p entrelacé par swscale, dans 120 cas :
- 5 tailles, dont des largeurs impaires et non multiples du bloc ;
- PQ dynamique, PQ avec tramage, `chroma=0`, HLG ;
- entrées P010 et yuv420p10 ;
- voies AVX2, SSE4.1 et C (RTX 3050 portable, Ryzen).

**Une voie AVX** sans AVX2 (Sandy et Ivy Bridge : les flottants sur 8 voies, les entiers en deux moitiés SSE) a été écrite et essayée. Elle donnait les mêmes images au bit près, 100 cas sur 100 sur le vrai Sandy Bridge de Zetta. **Mais elle était plus lente.**

Mesures sur Zetta (i5-2450M, chaîne hybride du serveur jusqu'à `hwupload`, 30 s, 3 passes, machine au calme) :

| Variante | Forrest 4K HDR10 | Interstellar 4K HDR10 |
|---|---|---|
| Binaire actuel (yuv420p puis conversion) | 25,83 · 25,69 · 25,80 s | 32,53 · 32,54 · 32,72 s |
| SSE4.1, yuv420p puis conversion | 26,09 · 26,11 · 25,88 s | 32,78 · 32,65 · 32,69 s |
| **SSE4.1, NV12 direct** | **25,64 · 25,55 · 25,70 s** | **32,02 · 32,32 · 32,10 s** |
| AVX, NV12 direct | 26,80 · 26,72 · 26,83 s | 34,06 · 34,09 · 33,93 s |

- **NV12 direct : −1,6 à −1,7 %** face au même binaire qui convertit après, et −0,5 à −1,4 % face au binaire actuel.
- **AVX : +4 à +6 %** de temps, et +4,5 % de temps processeur (96,7 s contre 92,4 s sur Forrest). Il est aussi plus lent sur Zen 3. Sans AVX2, les entiers repassent par deux moitiés SSE, et ces allers-retours coûtent plus que les 8 voies ne rapportent.

Retenu : la sortie NV12. La voie AVX est retirée du filtre. Pour L'Odyssée, voir la section sur la mémoire de la carte, plus haut.

### Zetta dans le vrai serveur (2026-12-06)

**Conditions.** Zetta = Samsung 300E (i5-2450M, Sandy Bridge, 2 cœurs / 4 fils, AVX sans AVX2, HD 3000), Debian 13, sur secteur.
- **Serveur** : `main` à `3e12d415`, exporté par `git archive` (rien du dossier de travail), construit pour linux/amd64 (`CGO_ENABLED=0`). Lancé sous `systemd-run`, dossier de données jetable, `127.0.0.1:8099`.
- **FFmpeg** : `9.1-protoflix-nv12`, construit le 2026-12-05 pour la mesure du NV12 (`/home/protoflix/cmp/ffz/ffmpeg-new`, recopié avec ses bibliothèques hors du dossier de données ; 0070, 0080 et 0090 vérifiés par leurs options). C'est le FFmpeg le plus récent de Zetta, et celui de la mesure du NV12 direct. Son filtre a encore la voie AVX, retirée depuis : une enveloppe ajoute `avx=0` à `tonemap_protoflix`. On obtient ainsi la variante retenue (SSE4.1, NV12 direct). `ffprobe` : la construction officielle de 0064 (`ff-now`).
- **Films** : les extraits du banc (environ 2 min), en liens durs : Forrest 4K HDR10 (HEVC 10 bits, AAC), Interstellar 4K HDR10 (HEVC 10 bits, DTS), Heart 4K SDR (HEVC 8 bits, E-AC-3), L'Odyssée 4K HDR10 IMAX (HEVC 10 bits à environ 20 Mb/s).
- **Lecteur** : `spectateurs.py` adapté. Lecture web 1080p H.264 (`web-chromium@1`), à 1× dès le premier segment, 30 s chargées d'avance au plus, progression toutes les 5 s. Une attente est comptée quand la seconde suivante manque ; le pas est de 1 s. Chaque lecture dure 100 s, et le portable refroidit sous 58 °C avant chacune.

**La chaîne que le serveur trouve.** `transcoding: chain found` : `vaapi:/dev/dri/renderD128`, Intel i915 (pilote i965), intégrée, `max_encodes` 4. Elle décode H.264, MPEG-2 et l'entrelacé, pas le HEVC, et n'encode pas le HEVC. `transcoding: hardware chain` : `tone_filter` (nos tons sur le processeur) oui, tons sur la carte non.
- Pour ces films, c'est donc la **chaîne hybride** : décodage HEVC sur le processeur (`-skip_loop_filter noref`, fils automatiques, le serveur n'en donne pas), `zscale` vers 1080p (0070), `tonemap_protoflix dynamic=1` en NV12, `hwupload`, puis `h264_vaapi` en VBR.
- Débits vidéo : Forrest 3,5 Mb/s, Interstellar 5,4 Mb/s, Heart 12 Mb/s.
- Son : Forrest garde son AAC ; les autres passent en AAC 5.1 à 640 kb/s (`-threads:a 1`).
- x264 n'est pas utilisé.

**Un spectateur par film**, `when_too_slow = best_quality` (le défaut), deux séries :

| Film | Premier segment | Attentes | Temps d'attente | Position à 100 s | Processeur | Pic de mémoire FFmpeg |
|---|---|---|---|---|---|---|
| Forrest (1920×802) | 1,44 · 1,47 s | 1 · 1 | 1,0 · 1,0 s | 99,1 s | 93 % | 377 Mo |
| Interstellar (1920×1080) | 1,70 · 1,76 s | 41 · 42 | **17,1 · 16,1 s** | 83,1 · 84,0 s | 94 % | 490 Mo |
| Heart (1920×800) | 1,36 · 1,33 s | 3 · 3 | 1,1 · 1,1 s | 99,7 · 99,4 s | 97 % | 238 Mo |
| L'Odyssée HDR10 (1920×1080) | 2,08 · 2,04 s | 28 · 28 | **44,1 · 44,2 s** | 56,0 s | 99 % | 352 Mo |

- La chaleur monte à 95-96 °C à chaque lecture.
- Forrest et Heart tiennent, à une attente d'environ 1 s près.
- Interstellar perd 16 à 17 s en 100 s, soit environ 0,84×.
- L'Odyssée perd 44 s, soit 0,56× : c'est son décodage, déjà vu seul à 0,5×.
- `never_pause` n'a pas été essayé : il baisse l'image, et les compromis sur cette machine seront décidés plus tard.

**Deux spectateurs à la fois** (5 s d'écart, même compte) : le serveur **admet les deux**, sans 503.

| Paire | Film | Premier segment | Attentes | Temps d'attente | Position à 100 s |
|---|---|---|---|---|---|
| Forrest + Heart (1) | Forrest | 1,45 s | 28 | 42,1 s | 58,0 s |
| | Heart | 2,97 s | 24 | 52,5 s | 48,0 s |
| Forrest + Heart (2) | Forrest | 1,38 s | 28 | 41,2 s | 59,0 s |
| | Heart | 2,76 s | 24 | 52,4 s | 48,0 s |
| Interstellar + Heart | Interstellar | 1,71 s | 23 | 54,2 s | 46,0 s |
| | Heart | 3,22 s | 23 | 53,3 s | 47,0 s |

Les deux lectures tombent à environ 0,5×, le processeur est à 99 %, et les conversions prennent jusqu'à 713 Mo. **L'admission n'est pas la limite ; elle est trop large ici.** Elle compte les encodages de la carte (4), alors que la place manque au processeur, qui décode et fait les tons.

**Où va le temps, Interstellar.** La commande du serveur, lancée à la main : même FFmpeg, mêmes options, fichier lu directement, sans `-readrate`. 30 s depuis le début, sortie nulle, ajoutée étape par étape. Deux passes ; elles diffèrent de moins de 1 %.

| Étape ajoutée | Processeur (`utime`) | Durée | Écart de durée |
|---|---|---|---|
| Décodage seul | 54,4 · 54,3 s | 15,2 · 15,0 s | |
| + `zscale` vers 1080p | 64,6 · 65,1 s | 17,8 · 18,1 s | +2,8 s |
| + `tonemap_protoflix dynamic=1` | 114,1 · 113,1 s | 31,0 · 30,9 s | **+13,0 s** |
| + `format=nv12,hwupload` | 115,6 · 115,1 s | 32,1 · 32,1 s | +1,1 s |
| + `h264_vaapi` | 119,6 · 118,4 s | 33,2 · 33,0 s | +1,1 s |
| Commande entière (son AAC 5.1, HLS) | 124,5 · 124,1 s | **34,5 · 34,5 s** (0,87×) | +1,4 s |

Le processeur tourne entre 2,45 et 2,64 GHz en moyenne pendant ces passes.

**Profil de la commande entière** (`perf record -F 997`, 30 s, 35,5 s sous `perf`) :
- **Par fil** : filtres 51,4 % ; les 5 fils du décodeur HEVC 43,8 % (8,6 à 8,9 % chacun) ; encodeur AAC 3,3 % ; décodeur DTS 0,75 % ; `h264_vaapi` 0,33 %. Le pilote i965 pèse 0,05 % : l'encodage de la carte ne coûte presque rien au processeur.
- **Par fonction** :
  - `tonemap_rows_sse4` **38,5 %** ;
  - `zscale` (0070, `half_slice` et `half_cols_sse2`) 8,7 % ;
  - `ff_prefetch_mmxext` (0041) 5,1 % ;
  - `measure_slice` (le pic de `dynamic=1`, en C) 2,0 % ;
  - forces de bord 2,0 % ;
  - filtre vertical luma 1,8 % ;
  - `hls_filter` 1,3 % ;
  - résidus 1,25 % ;
  - CABAC 0,9 % ;
  - AAC (treillis et paires) 1,7 %.
- **Dans `tonemap_rows_sse4`** (adresses relevées par `perf script`, désassemblées) : les lectures de tables, une voie à la fois, font environ un tiers du filtre. Ce sont `insertps` 12,7 %, `movss` 6,8 %, `pextrd` 6,4 %, `movq` 4,1 %, `movd` 2,4 % et `movslq` 2,0 %. `divps` (la courbe de Hable) pèse 4,2 %. Sur 4 pixels, le filtre fait 3 lectures de 4 dans la table PQ et 6 dans celle du gamma : deux par canal, l'entrée et sa voisine.

**Ce qui limite Zetta.** Le processeur, entièrement. La carte encode sans peine et ne coûte rien au processeur. Ce qui pèse :
- les tons, 38,5 % du processeur et +13 s sur 30 s ;
- le décodage HEVC, environ 44 % ;
- `zscale`, environ 9 %.

**Gains sans perte, par taille attendue** :
1. **Les lectures de tables du filtre de tons en SSE4.1** : essayé ci-dessous, retenu à l'essai.
2. **`zscale` 0070 en anneau de 8 lignes** (F-2), 8,7 % de la chaîne et limité par la mémoire ; même calcul, donc au bit près. Gain de l'ordre de 2 à 4 % de la chaîne s'il retire la moitié des relectures. Non mesuré.
3. **`measure_slice` en vecteurs** : 2 % de la chaîne. Les mêmes opérations en flottants, sans FMA en SSE4.1, donc au bit près. Au plus 1,5 %.
4. **Le décodeur HEVC** : DEC-3, deux bords de 8 lignes par appel, et les forces de bord. Le préchargement du filtre de blocs et la PGO ou la LTO ont déjà été mesurés et écartés (plus haut) ; rien de neuf ici pour les reprendre.

La voie AVX du filtre n'est pas reprise : +4 à 6 % de temps, mesuré la veille.

**Essai : les lectures de tables du filtre en SSE4.1.** Prototype sur Zetta : arbre FFmpeg de développement recopié depuis `/root/v2/dbk` (9.1, série jusqu'à 0092, sans VA-API, GCC 14.2), avec le filtre de `3e12d415`. Rien n'est changé dans `engine/ffmpeg`.
- **B** : dans `oetf_sse4`, l'entrée du gamma et sa voisine sont lues ensemble, 8 octets par voie (`_mm_load_sd`), puis séparées par `unpcklps` et `movlhps` / `movhlps`. Cela fait 4 lectures et 4 mélanges, au lieu de 8 lectures et 8 insertions.
- **C** : B, plus les indices passés par la mémoire (un tableau de 4 entiers et une barrière `asm`), au lieu de `pextrd`, qui coûte 2 micro-opérations sur Sandy Bridge, dont une sur son seul port de mélange. Cela vaut pour les 9 lectures de 4.

**Au bit près** (`framemd5`, 240 images de chaque film, 10 s à partir de 40 s mises en 1080p 10 bits par la même chaîne, puis `tonemap_protoflix dynamic=1` vers NV12) : A, B, C et le FFmpeg de production (`avx=0`) donnent la même empreinte, sur Interstellar comme sur Forrest.

**Le filtre seul** (même entrée en mémoire, 240 images, un fil, A/B/C en alternance, la première passe écartée, médiane de 3) :

| | A (aujourd'hui) | B | C |
|---|---|---|---|
| Interstellar 1080p | 9,30 s | 8,66 s (−6,8 %) | **8,42 s (−9,4 %)** |
| Forrest 1920×802 | 6,94 s | 6,47 s (−6,8 %) | **6,30 s (−9,3 %)** |

Avec 4 fils de filtre (A contre B seuls, la première passe écartée) : Interstellar 16,65 et 16,59 s → 15,58 et 15,56 s (−6,4 %), Forrest 12,35 → 11,66 s (−5,6 %).

**Dans la chaîne** (décodage `noref`, `zscale`, tons vers NV12, fils automatiques comme le serveur, 30 s, sortie nulle ; A contre C en alternance, la première passe écartée, médiane de 3) :

| | A | C |
|---|---|---|
| Interstellar, processeur | 120,27 s | 114,55 s (−4,8 %) |
| Interstellar, durée | 32,39 s (0,93×) | **30,88 s (0,97×, −4,7 %)** |
| Forrest, processeur | 94,23 s | 91,09 s (−3,3 %) |
| Forrest, durée | 25,74 s | **24,78 s (−3,7 %)** |

A est construit par GCC 14.2 sur Zetta ; le FFmpeg de production (`ffmpeg-new`, construit sous Ubuntu 26.04) fait la même chaîne en 31,1 s. Le gain se lit donc entre A et C, pas face à la production.

**Le nombre de fils n'est pas un levier.** Même chaîne avec le FFmpeg de production, Interstellar, 30 s, en alternance, la première passe écartée (2 passes gardées, durée puis processeur) :

| Fils (décodage / filtres) | Durée | Processeur |
|---|---|---|
| automatiques, comme le serveur (5 / 4) | 31,05 · 31,13 s | 114,3 · 115,0 s |
| 2 / auto | 31,00 · 30,76 s | 113,1 · 111,8 s |
| 3 / auto | 30,76 · 30,83 s | 114,6 · 114,7 s |
| 2 / 2 | 31,20 · 31,28 s | 110,6 · 110,7 s |

Les durées sont à 1 % les unes des autres. 2 / 2 prend 3,5 % de processeur en moins, sans gagner de temps.

**La variante C est le plus gros gain sans perte de cette série.** Interstellar n'y passe pas encore le temps réel : il manque environ 3,5 s pour 30 s de film, une fois l'envoi, l'encodeur et le son comptés (table des étapes). À porter dans `engine/ffmpeg/filters`, avec les tests au bit près du filtre (120 cas : tailles, PQ, HLG, P010). Pas encore vérifié au bit près avec B et C : HLG, Dolby Vision 5 et P010.

### Zetta : les gains du filtre portés (2026-12-06)

**Ce qui change dans `filters/vf_tonemap_protoflix.c`** (rien d'autre dans `engine/ffmpeg`) :
- **Voie SSE4.1, la variante C ci-dessus.** Les indices des tables passent par la mémoire (`gather1_4s`), au lieu de `pextrd`. Dans `oetf_sse4`, l'entrée du gamma et sa voisine sont lues d'une seule lecture de 8 octets (`load2_sse4`, un `movsd`), puis séparées.
- **`measure_slice`** (le pic de `dynamic=1`) calcule 4 échantillons à la fois en SSE2, sur tout x86-64. Ce sont les mêmes opérations dans le même ordre, sans FMA : les mêmes codes. Ses trois divisions par échantillon, faites une à une, étaient l'essentiel de son temps.
- **Les voies AVX2, AVX-512 et C sont inchangées** : `tonemap_rows_avx2`, `_avx2g`, `_avx512`, `_avx512g` et `_c` sont identiques, instruction par instruction (`objdump`), avant et après. Seul `measure_slice` change aussi sur ces machines.

**Au bit près.** `framemd5`, le filtre actuel (A) face au nouveau, dans le même arbre de développement de Zetta (9.1, série jusqu'à 0092, GCC 14.2) :
- **Synthétique : 504 cas.** Codes 10 bits au hasard, 9 tailles (1×1, 3×1, 5×7, 17×17, 33×5, 130×66, 641×359, 1921×803, 1920×1080), entrée yuv420p10 et P010, sortie yuv420p et NV12, 1 et 4 fils. Options : `peak=1000`, `peak=100`, `dynamic=1`, `dynamic=1:dither=1`, `chroma=0`, `curve=bt2390`, `trc=hlg`.
- **Vraies images : 48 cas.** 4 s d'Interstellar, de Forrest et de L'Odyssée HDR10, mis en 1080p par `zscale` (0070). Entrées P010 et yuv420p10, sorties NV12 et yuv420p. Options : `dynamic=1`, `dynamic=1:dither=1`, `chroma=0`, et les mêmes images lues comme du HLG.
- **Dolby Vision : 6 cas en profil 8.1 et 32 en profil 5.** L'Odyssée DV8, dont 4 cas remis en forme par son RPU (`trc=dovi`, avec et sans `dynamic=1`). Mystery Box DV5 : 120 images 4K60 par cas, à 10 et 50 s, en 4K et après `zscale` 1080p. Options : par défaut, `dynamic=1`, `dynamic=1:dither=1`, `chroma=0`.
- **Résultat : 558 + 32 cas identiques sur 558 + 32**, avec la variante C seule. Avec C et `measure_slice` : **564 + 32 sur 564 + 32**, dont 6 cas DV5 ajoutés au premier jeu.
- **`measure_slice` sur le Ryzen 7 5700G de la tour** : petit banc à part, scalaire contre SSE2, 1 fil, une image réelle 1080p et 39 images au hasard (tailles quelconques, planaires et P010). Histogrammes, sommes et nombres identiques dans les 40 cas. Temps : 0,48 ms par image 1080p avant, 0,31 ms après (×1,5, 5 séries de 300 images, MSYS2 GCC `-O3`).
- La production de Zetta (`ffmpeg-new`, `avx=0`), la reconstruction de `HEAD` sous Ubuntu 26.04 et le nouveau FFmpeg donnent la même empreinte sur la chaîne d'Interstellar et de L'Odyssée.

**Dans la chaîne, arbre de développement** (décodage `noref`, `zscale` vers 1080p, tons `dynamic=1` vers NV12, fils automatiques comme le serveur, 30 s, sortie nulle). Binaires en alternance, sous 58 °C et au repos avant chaque passe, la première passe écartée, médiane de 3. Processeur entre 2,60 et 2,74 GHz en moyenne.

| | A (aujourd'hui) | C | C + `measure_slice` |
|---|---|---|---|
| Interstellar, durée | 32,34 s (0,93×) | 31,01 s (−4,1 %) | **30,87 s (0,97×, −4,5 %)** |
| Interstellar, processeur | 119,3 s | 114,2 s | 113,7 s (−4,7 %) |
| Forrest, durée | 25,85 s | 24,82 s (−4,0 %) | **24,47 s (−5,3 %)** |
| Forrest, processeur | 94,6 s | 90,9 s | 89,8 s (−5,1 %) |

`measure_slice` seul : −0,5 % sur Interstellar et −1,4 % sur Forrest. Chaque passe de C + `measure_slice` est sous chaque passe de C.

**Non retenu : `zscale` 0070 deux lignes à la fois en SSE2** (F-2). C'est ce que fait déjà la voie AVX2 (`half_rows2_avx2`) : les dix lignes d'entrée de deux lignes de sortie sont lues une fois, au lieu de lire quatre fois chaque ligne. Mêmes sommes, donc au bit près : 116 cas sur 116 identiques (9 tailles de 8×4 à 4000×2004, 8 et 10 bits, 3 positions de chrominance, 1 et 4 fils, et 3 s de 4 films). Un « anneau de 8 lignes » qui filtrerait les colonnes d'abord changerait l'ordre des arrondis : il ne serait pas au bit près. **Mais rien n'est gagné.**
- Dans la chaîne : Interstellar 31,08 s contre 30,87 s sans lui (+0,7 %), Forrest 24,82 s contre 24,47 s (+1,4 %).
- Seul, 192 images 4K 10 bits en mémoire vers 1080p, la première passe écartée : 4 fils, 2,15 · 2,08 · 2,14 s contre 2,12 · 2,10 · 2,18 s, processeur 3,64 · 3,63 · 3,70 s contre 3,61 · 3,60 · 3,60 s ; 1 fil, processeur 2,66 · 2,68 · 2,57 s contre 2,67 · 2,60 · 2,66 s.
- Sur Sandy Bridge, la passe des lignes ne semble donc pas limitée par les relectures : les lignes déjà lues sont sans doute encore dans le cache, et le préchargement suit. Non vérifié par compteurs.

**Construction proche de la production.** `ffmpeg-new`, la production de Zetta, est construit sous Ubuntu 26.04 (GCC 15.2.0-16ubuntu1). On a refait le même environnement sur Zetta : `debootstrap` d'Ubuntu 26.04 (`resolute`), les paquets de construction d'Ubuntu (x264, zimg, libva, libdrm). Puis deux constructions, avec la configuration exacte de `ffmpeg-new` (lue dans `-version`) :
- **`head`** : FFmpeg 9.1, les correctifs et filtres de `HEAD` ;
- **`zetta`** : les mêmes, avec le nouveau filtre. Seul `vf_tonemap_protoflix.c` diffère.

**La commande entière du serveur** : chaîne hybride VA-API, `h264_vaapi` VBR aux débits du serveur (5,4 Mb/s et 12 Mb/s), HLS fMP4, son AAC 5.1 à 640 kb/s pour Interstellar, son copié pour L'Odyssée. Arguments de `cmd-protoflix-auto-*.json`, sans `-readrate`, 30 s depuis le début. `ffmpeg-new` reçoit `avx=0`, comme dans la section précédente. Mêmes précautions que ci-dessus, médiane de 3, processeur entre 2,44 et 2,58 GHz.

| | Production (`ffmpeg-new`, `avx=0`) | `head` reconstruit | **Nouveau (`zetta`)** |
|---|---|---|---|
| Interstellar, durée | 34,93 s (0,86×) | 34,94 s (0,86×) | **33,34 s (0,90×)** : −4,6 % |
| Interstellar, processeur | 125,2 s | 125,4 s | 120,0 s (−4,2 %) |
| L'Odyssée HDR10, durée | 50,62 s (0,59×) | 51,14 s (0,59×) | **49,52 s (0,61×)** : −2,2 % face à la production, −3,2 % face à `head` |
| L'Odyssée HDR10, processeur | 194,7 s | 196,1 s | 189,0 s (−3,0 %) |

Passes gardées, durée : Interstellar 34,75 · 34,93 · 35,09 s (production), 34,94 · 34,65 · 34,98 s (`head`), 33,24 · 33,37 · 33,34 s (nouveau) ; L'Odyssée 50,39 · 50,78 · 50,62 s, 51,26 · 51,05 · 51,14 s, 49,52 · 49,27 · 49,76 s.

- La reconstruction de `head` va aussi vite que la production (à 1 % près) : l'environnement est le bon.
- **Interstellar reste sous le temps réel** : 0,90×, il manque encore environ 3,3 s pour 30 s de film. L'Odyssée reste à 0,61× : c'est son décodage.

**Nouveau profil** (`perf record -F 997`, la commande entière avec le nouveau FFmpeg, Interstellar, 30 s) :
- **Par fil** : filtres 48,5 % (51,4 % avant) ; les 5 fils du décodeur HEVC 46,4 % ; AAC 3,5 %.
- **Par fonction** : `tonemap_rows_sse4` **36,3 %** (38,5 % avant) ; `zscale` 9,0 % (`half_slice` 6,4 %, `half_cols_sse2` 2,6 %) ; `ff_prefetch_mmxext` (0041) 5,2 % ; forces de bord 2,2 % ; filtre vertical luma 1,9 % ; `measure_slice` **1,0 %** (2,0 % avant).

**Ce qui reste, sans perte :**
- Les tons restent le premier poste. Ce qui coûte encore : les lectures de tables, une voie à la fois (sans AVX2, pas de lecture groupée), et `divps` de la courbe de Hable.
- Le décodeur HEVC : DEC-3 et les forces de bord (section du 2026-12-05).
- `zscale` : seulement par un calcul plus court, pas par moins de relectures (essai ci-dessus).

### Zetta : troisième passe (2026-12-06)

**Ce qui change** (rien d'autre dans `engine/ffmpeg` que `filters/vf_tonemap_protoflix.c` et `filters/vf_tonemap_protoflix_template.c`). Tout se joue dans la voie SSE4.1 : ce sont des défauts de GCC dans le code de Sandy Bridge, relevés instruction par instruction (`perf record`, adresses désassemblées).
- **Conversion des entiers 16 bits en flottants** (`u16tof_sse4`) : GCC la faisait voie par voie (`pextrw` puis `cvtsi2ss`, 2 micro-opérations chacun, dont une sur le seul port de mélange). Désormais `pmovzxwd` (lu directement en mémoire) puis `cvtdq2ps`.
- **Gamma** (`oetf_sse4`) : l'entrée est déjà dans [0, 1], donc un `maxps` contre le bas de la table remplace les masques, et le `pminsd` de borne haute disparaît.
- **Courbe de Hable** : les constantes sont lues en mémoire, déjà diffusées sur 4 voies (`hk` dans le contexte), au lieu d'être reconstruites à chaque bloc par `movss` + `shufps`. Les opérations, leur ordre et la division restent les mêmes.
- **`curve=bt2390` devient une voie à part** (`MODE_PQC`) : la voie Hable ne porte plus les indices gardés pour la courbe, ni le test.
- **Chrominance** : les sommes entières en voies de 32 bits, élargies à la lecture, puis prises modulo 2^16 avant la conversion. Le modulo garde le même résultat que les `uint16` d'avant, y compris pour des codes hors des 10 bits. Les pixels pairs des deux moitiés sont pris en un seul mélange (`EVENJOIN`).
- **Les voies AVX2, AVX-512, NEON et C gardent le même texte.** Les nouveautés sont des crochets du gabarit, et leurs valeurs par défaut redonnent le code d'avant. Vérifié par `objdump` (arbre de développement, GCC 14.2) :
  - l'ancien filtre avec le nouveau gabarit donne le même code machine, instruction par instruction, pour `tonemap_rows_c`, `_avx2`, `_avx2g`, `_avx512`, `_avx512g` et `_sse4` ;
  - avec le nouveau filtre entier, `_c` est identique ; `_avx2`, `_avx2g` et `_avx512g` ne diffèrent que par le nom des registres vectoriels et des places de pile ;
  - `_avx512` et `measure_slice` diffèrent en plus par l'ordre de quelques chargements, et `_avx512` par 2 `vpternlogd` qui lisent la pile au lieu d'un registre. Ce sont les mêmes calculs : GCC numérote autrement quand des déclarations s'ajoutent au fichier.
  - Ces voies n'ont pas été exécutées : Zetta n'a pas d'AVX2.

**Au bit près** (`framemd5`, le filtre de `HEAD` contre le nouveau, même arbre de développement, mêmes jeux que la section précédente) :
- 504 cas synthétiques, 48 sur de vraies images, 6 Dolby Vision 8.1 : **558 identiques sur 558**.
- Mystery Box Dolby Vision 5 : **32 identiques sur 32** (120 images par cas).
- Une étape intermédiaire, sans le modulo 2^16, différait dans 192 cas. C'étaient tous des cas synthétiques yuv420p10 aux codes hors des 10 bits, avec `chroma=1` : les sommes en 32 bits ne débordaient plus comme en 16 bits. Le modulo a réglé cela.
- Construction de production (ci-dessous) : la production (`ffmpeg-new`, `avx=0`), `head` reconstruit et le nouveau FFmpeg donnent la même empreinte sur la chaîne du serveur (`zscale`, tons `dynamic=1`, NV12). Cas vérifiés : 5 s d'Interstellar à 40 s et de L'Odyssée HDR10 à 40 s.

**Le filtre seul** : cycles et instructions en mode utilisateur (`perf stat`). Entrée : 120 images 1080p 10 bits d'Interstellar en mémoire. Réglages : un fil, `peak=1242:dynamic=1`, NV12. 4 passes en alternance, la première écartée, médiane de 3 :

| Compilateur | Avant (`HEAD`) | Après | Écart |
|---|---|---|---|
| GCC 14.2 (arbre de développement) | 12,77 G cycles, 24,40 G instructions | **10,60 G cycles**, 19,45 G instructions | −17,0 % de cycles |
| GCC 12.4 (celui du paquet officiel) | 13,11 G cycles, 25,13 G instructions | 11,27 G cycles, 20,43 G instructions | −14,0 % de cycles |

Les étapes, GCC 14.2, en cycles : conversion des entiers 11,38 G, gamma 11,19 G, puis 11,10 G. Ensuite constantes de Hable, courbe à part et mélange des pixels pairs 10,86 G, lecture directe 10,66 G, chrominance en 32 bits 10,60 G. Mesures d'étape plus rapides : une ou deux passes chacune, même entrée. Le modulo 2^16 ajouté ne coûte rien de mesurable.

**Dans la chaîne, arbre de développement.** Décodage `noref`, `zscale` vers 1080p, tons `peak=1242:dynamic=1` vers NV12, fils automatiques comme le serveur. Interstellar, 30 s, sortie nulle. Binaires en alternance, au repos et à 57-59 °C au départ de chaque passe, la première passe écartée, médiane de 3. Processeur entre 2,62 et 2,71 GHz en moyenne.

| | `HEAD` | **Nouveau** |
|---|---|---|
| Durée | 30,96 s (0,97×) | **28,60 s (1,05×), −7,6 %** |
| Processeur | 113,8 s | 105,2 s (−7,6 %) |

**Construction de production** (Ubuntu 26.04, GCC 15.2.0-16ubuntu1, configuration exacte de `ffmpeg-new`, comme la section précédente). Seul le filtre diffère entre `head` et le nouveau (`zetta3`). **Le gain y est bien plus petit.**
- Filtre seul, instructions en mode utilisateur (60 images, un fil, mêmes réglages) : `head` 11,19 G, nouveau 10,28 G (−8,1 %). Avec GCC 14.2, sur les mêmes 60 images : 12,20 G → 9,72 G (−20 %).
- GCC 15 produisait donc déjà un meilleur code que GCC 14 pour l'ancien filtre, et un moins bon pour le nouveau. Non analysé : il faut désassembler `tonemap_rows_sse4` de la construction GCC 15, comme on l'a fait pour GCC 14.
- **La commande entière du serveur**, mêmes conditions que la section précédente (VA-API, HLS fMP4, son, 30 s, `ffmpeg-new` avec `avx=0`, sous 58-60 °C au départ). 4 passes, les trois binaires alternés, la première écartée, médiane des passes 2 à 4 (`/root/t3/tm.log`, `med.sh`) :

| Film | Production (`ffmpeg-new`, `avx=0`) | `head` reconstruit | Nouveau (`zetta3`) | Face à la production | Face à `head` |
|---|---|---|---|---|---|
| Interstellar | 34,84 s (0,86×), processeur 124,7 s | 33,27 s (0,90×), 119,5 s | **32,61 s (0,92×)**, 117,0 s | −6,4 % | −2,0 % |
| L'Odyssée HDR10 | 50,44 s (0,59×), 192,9 s | 49,51 s (0,61×), 188,0 s | **48,95 s (0,61×)**, 186,9 s | −3,0 % | −1,1 % |

  Passes 2 à 4 : Interstellar production 34,80 · 34,84 · 35,01 s, `head` 33,50 · 33,15 · 33,27 s, nouveau 32,97 · 32,31 · 32,61 s ; L'Odyssée production 50,44 · 50,60 · 50,33 s, `head` 49,34 · 49,59 · 49,51 s, nouveau 49,09 · 48,91 · 48,95 s. Interstellar ne passe pas encore le temps réel avec la construction de production. Il y passe avec GCC 14.2 dans l'arbre de développement (1,05× sur la chaîne sans encodage ni son, ci-dessus).
- La mesure des instructions (60 images) a été faite pendant cette série : le nombre d'instructions n'en dépend pas, mais la passe qu'elle chevauchait a pu être ralentie un peu.

**Essayé, non retenu :**
- **`zscale` 0070, taps symétriques.** À la phase 0,5 du passage 4K → 1080p, les 8 coefficients sont symétriques. On peut donc additionner les lignes deux à deux avant `pmaddwd` : 2 multiplications au lieu de 4.
  - `zscale` seul (48 images 4K 10 bits en mémoire, un fil) : 1,70 G → 1,57 G cycles (−8 %).
  - Dans la chaîne : 28,15 s contre 28,41 s (−0,9 %).
  - Mais la somme de deux échantillons en 16 bits signés déborde au-delà de 16383. Les vrais films 10 bits et tous les cas 8 bits sont identiques. Les cas synthétiques 10 bits aux codes hors plage, eux, diffèrent : 54 cas sur 116. **Pas au bit près, donc écarté.** Le seul moyen de le rendre exact serait de vérifier la plage de chaque ligne, ce qui mangerait le gain.
- **Retirer le préchargement de 0041** (filtre de blocs HEVC) : il reste utile.
  - Décodage seul, Interstellar 30 s, `noref`, fils automatiques : 150,8 G cycles avec, 157,5 G sans (+4,4 %) ; 14,62 s contre 14,95 s.
  - Chaîne : 28,41 s avec, 28,75 s sans (+1,2 %). 0041 reste.
- **Forces de bord du décodeur HEVC** : 2 à 2,5 % de la chaîne. Le code amont compare déjà les vecteurs par plages (`mvf_run_equal`). Le gain possible est sous 1 %, non essayé.

**Ce qui reste :** comprendre pourquoi GCC 15 tire moins du nouveau code que GCC 14 (la production est construite avec GCC 15). Avec GCC 14, le décodage HEVC pèse maintenant plus que les tons. Pour les tons, `divps` de Hable et les lectures de tables, une voie à la fois, sont le cœur restant. Il faudrait AVX2 pour les grouper.

### Pixel 6 : optimisation de notre FFmpeg (2026-12-06)

Le Pixel 6 (gs101) est le serveur de tous les jours : tout a été mesuré à côté de `protoflix-test`, sans le toucher ni rien déployer, dans `/opt/pfbanc-pixel`. Avant chaque passe : personne en lecture (journal du serveur, FFmpeg du service média, Jellyfin), chargeur branché, SSD présent, et le téléphone refroidi sous 55 °C. Construction croisée arm64 comme `build.sh` (GCC 12.2, `-O3 -fno-tree-vectorize`), dans un conteneur Debian 12 limité à 4 cœurs. Le Pixel n'a ni `perf` ni `time` : un petit échantillonneur (`perf_event_open`, horloge du processeur, piles du noyau) et un chronomètre (durée, processeur, mémoire, températures, fréquences des trois groupes de cœurs) ont été écrits pour l'occasion.

**La référence.** A est `main` construit ainsi. Il donne le même décodage et le même `zscale` que le binaire déployé ; le filtre de tons diffère, mais seulement par les changements voulus de la V2 (`chroma=1` et la suite, commits d'après le 30 novembre). Toutes les comparaisons se font donc contre A.

**Où passe le temps, chaîne du processeur** (DV5, HLG, ou repli quand la puce est pleine : décodage logiciel `-threads 4 -skip_loop_filter noref`, `zscale` bicubique vers 1080p, `tonemap_protoflix=peak=1000:dynamic=1`, x264 `veryfast` CRF 15 plafonné à 8 Mb/s, `-threads 8`). Interstellar à 30 min, 20 s : 28,0 s, 168 s de processeur, **0,71×** ; 47 → 90 °C, X1 à 1,81 GHz en moyenne.
- x264 : 55 % ; décodage HEVC : 25 % ; filtre de tons (NEON) : 11,6 % ; zimg : 6,6 % plus sa part de libc ; mesure du pic : 0,5 %.
- Dans le filtre de tons, **un quart des échantillons** tombent sur les sorties d'index des registres vectoriels vers les registres entiers (les lectures de table), et GCC 12 convertit les 16 bits en flottants voie par voie (240 `umov` + `ucvtf` dans la fonction des lignes).

**Où passe le temps, chaîne de la puce** (HDR10 : décodage MFC, `scale_g2d` avec `tonemap=bt2390`, encodage MFC à 12 Mb/s). Même extrait : 5,60 s, 3,88 s de processeur dont **3,65 s dans le noyau** (93 %). Ce temps est presque tout de l'entretien de cache :
- 38 % : `dcache_clean_poc` par `vb2_dma_sg_prepare` ← `mfc_dec_qbuf`, le nettoyage de chaque tampon de capture 4K (environ 25 Mo) à chaque remise au décodeur ;
- 12 % : attente du verrou des ioctl V4L2 ;
- 8,4 % : nettoyage à `dma_buf_map_attachment` de la sortie du G2D ; 7,4 % : invalidation au démontage (`g2d_put_dmabuf`) ;
- 3,8 % et 2 % : préparation des tampons de l'encodeur.

Le pilote MFC (`noyau/gs101/modules/video/mfc/mfc.c` de Pixel Server) ne met pas `allow_cache_hints` : `V4L2_BUF_FLAG_NO_CACHE_CLEAN` y serait ignoré. Le gain passe donc par le noyau, pas par FFmpeg. Il n'y a pas non plus de tas DMA non caché (`/dev/dma_heap` : `system`, `default_cma_region`, `reserved`). Aucun changement sur cette chaîne : elle reste la même que celle de Jellyfin modifié, qui a les mêmes correctifs.

**Ce qui change, tout au bit près :**
- **0099 : la réduction de moitié exacte de 0070 en NEON** (`vf_zscale.c`). Jusqu'ici, sur ARM, 0070 laissait la main à zimg. Les mêmes sommes en 32 bits (`vmlal`), arrondies et saturées comme le code C (`vqrshrn`, `vqmovn`) ; deux lignes de sortie à la fois depuis leurs dix lignes d'entrée, et les colonnes paires et impaires par des lectures désentrelacées (`vld2`). Identique au chemin C de 0070 dans **280 cas sur 280** : 7 tailles (dont des largeurs impaires et non multiples de 8), 8 et 10 bits, 5 placements de la chrominance, 1 et 4 fils, images de film et `testsrc2`.
- **Filtre de tons, partie NEON** (`vf_tonemap_protoflix.c`) :
  - les index des tables sortent deux par deux (`umov x, v.d[n]` puis un décalage), soit deux fois moins de sorties de registres vectoriels ;
  - les 16 bits passent en flottants en deux instructions (`uxtl`, `ucvtf`), par le crochet `U16TOF` du gabarit ;
  - la mesure du pic (`measure_slice`) a sa boucle NEON, huit échantillons à la fois, mêmes opérations dans le même ordre que le code scalaire. Le compilateur contracte les deux de la même façon (`fmadd`/`fmla` des deux côtés).

  Identique à A dans **454 cas sur 454** (7 tailles de 1920×1080 à 1×1, P010 et yuv420p10, 8 jeux d'options, sortie yuv420p et NV12, 1 et 4 fils, Dolby Vision 8.1 `trc=dovi` sur L'Odyssée, HDR10 sur The Odyssey). La mesure seule : **72 sur 72** (3 films, 4 tailles, yuv420p10 et P010, PQ dynamique, tramage, HLG dynamique). Ces cas ont été passés avec le travail en cours sur la voie SSE4.1 de Zetta dans le gabarit ; la partie NEON n'y touche pas.

**La qualité de 0099, face à zimg sur ARM.** Référence : spline36 sur la source passée d'abord en 16 bits ; 12 images 4K → 1080p.
- Interstellar 10 bits : PSNR moyen 67,17 → **68,42 dB** (Y 65,88 → 66,93 ; U 71,57 → 74,75 ; V 73,24 → 77,53) ; SSIM 0,999894 → 0,999939.
- Heart 8 bits : identique à zimg au bit près (même `framemd5`).
- Après les tons (`dynamic=1`) : Interstellar 60,20 → **61,71 dB**, SSIM 0,999480 → 0,999728 ; Forrest (1920×802) 57,03 → **58,02 dB**, SSIM 0,999276 → 0,999616.

L'image gagne donc un peu, comme sur x86 avec 0070.

**Vitesse, un filtre seul** (un fil, épinglé sur un X1 à 1,83 GHz, images gardées en mémoire, binaires alternés, première passe écartée, médiane de 3 ; départ à 55 °C, pointe 70-78 °C ; temps de lecture à vide retiré) :

| Filtre | A | Après | Gain |
|---|---|---|---|
| `tonemap_protoflix` dynamique, 240 images 1080p | 8,55 s | **7,46 s** | −13 % (filtre seul, 8,32 → 7,23 s) |
| `zscale` 4K → 1080p bicubique, 360 images | 5,61 s | **4,37 s** | −23 % (filtre seul, 5,48 → 4,24 s) |

Passes : A 8,53 / 8,64 / 8,55 s ; D 7,46 / 7,46 / 7,46 s ; `zscale` A 5,58 / 5,61 / 5,61 s, D 4,38 / 4,35 / 4,37 s ; à vide 0,23 s (tons) et 0,13 s (`zscale`). D est le fichier actuel, avec le travail en cours sur SSE4.1 ; le même sans la partie NEON (E) fait 8,55 s, comme A. Par étapes, sur un banc précédent du même genre : A 8,64 s ; mesure NEON seule 8,62 s ; plus les index deux par deux 8,38 s ; le reste vient de `U16TOF`. Un premier passage de `zscale` sur 120 images avait donné A 2,18 s et 0099 1,56 s, plus bruité.

**Toute la chaîne du processeur** (commande du serveur ci-dessus, Interstellar à 30 min, 30 s, A et D alternés, passe de chauffe écartée, 55 °C au départ) : A 50,17 / 51,10 / 52,86 s, D 51,46 / 49,37 / 50,39 s. Médianes : **51,10 → 50,39 s** (0,59× → 0,60×), processeur 297 → 292 s. Le téléphone monte à 91-95 °C et le X1 tombe à 1,67-1,76 GHz : l'écart (−1,4 %) est de l'ordre du bruit. Les filtres ne font que 18 % de cette chaîne ; x264 et le décodage gardent le reste. Forrest n'a pas été passé (banc arrêté pour rendre le rapport).

**Essayé, non retenu :** `-mtune=cortex-x1` (même sortie) : 8,30 s contre 8,23 s sans, sur le filtre de tons. `-mcpu` n'a pas été essayé : le binaire doit tourner sur tout arm64.

**Face à Jellyfin** (mesures du 2026-11, plus haut, 30 s) : sans accélération, Jellyfin fait Interstellar en 53,2 s (0,56×), et 40,5 s (0,74×) avec la puce pour le décodage et l'encodage, les tons et la taille étant au processeur. Notre chaîne du processeur, qui ne sert qu'en repli, fait 0,71× sur 20 s et 0,59-0,60× sur 30 s (le téléphone chauffe), en CRF 15 au lieu de 23 : un peu au-dessus de Jellyfin sans accélération, à image plus fidèle. Notre chaîne de la puce reste à 3,9×.

**Reste à faire :**
- **le noyau :** `allow_cache_hints` dans le pilote MFC, puis `V4L2_BUF_FLAG_NO_CACHE_CLEAN` sur les tampons de capture que le processeur ne lit pas. C'est la plus grosse part du processeur de la chaîne de la puce ;
- **le filtre de tons NEON :** la table de l'OETF est rechargée à chaque `tbl`, et il reste des accès à la pile dans la fonction des lignes (gabarit commun) ;
- x264 et le décodage HEVC font 80 % de la chaîne du processeur : rien de sûr au bit près n'a été trouvé de ce côté.

### N100 : ce que change la nouvelle version (2026-12-06)

Le N100 du collègue (Ubuntu 26.04, noyau 7.0, 4 cœurs, 10 Go), compte `protoflix` sans root, machine redémarrée et au repos. Tout est dans `~/v3`, serveur de test sur `127.0.0.1:8197` en service utilisateur (rien n'écoutait sur 8097).

**Ce qui est comparé :**
- **Avant : la 1.0.0** (4a15ece3), l'archive linux-amd64 publiée (`dist/`), son serveur, son `protoflix-engine` et son FFmpeg. C'est la dernière version mesurée ici (« le plafond par film vérifié », « consommation par RAPL »).
- **Maintenant :** le serveur de `main` (81a7f4ef), construit sous Windows (`GOOS=linux GOARCH=amd64`, `CGO_ENABLED=0`, mêmes options que `build.sh`), et notre FFmpeg construit par `deploy/package/ffmpeg.sh` depuis l'arbre de travail (clé 9151d1dd : 5668a75a, les changements non validés de `vf_tonemap_protoflix*.c` et le correctif 0099, notre pilote Intel et QSV selon l'ADR 0054). 75 min sur la tour, Docker limité à 6 cœurs.
- Chaque serveur a sa copie de `~/cmp/pf-data`.

**Pour une machine Intel à carte intégrée, depuis la 1.0.0 :** la libération et le prêt des places (873d43aa) ; `chroma=1` par défaut dans le filtre de tons Vulkan (754960f4), donc une autre image sur la chaîne du N100 ; « Jamais de pause » avec la taille baissée en cours (0090, 0091) ; `-skip_loop_filter noref` quand le processeur décode du HEVC (8bf76812) ; plusieurs chaînes (ADR 0059, une seule ici) ; les correctifs d'amont de 0064. La commande de la carte est la même aux deux versions, à `-format_whitelist` près.

#### Le filtre de tons seul, sur le processeur (AVX2)

120 images d'Interstellar et de Forrest à 60 s, mises en 1080p par `zscale` bicubique comme le serveur, en yuv420p10 et en P010. Comparé à la construction officielle 0064 (clé 71fed0cd, la dernière avant 5668a75a), car la 1.0.0 n'a pas encore `chroma=1` et ne peut pas donner la même image.

**Au bit près : 128 cas sur 128** (`framemd5`). Cas essayés :
- 2 films, entrées yuv420p10 et P010, 1 et 4 fils ;
- options : `dynamic=1`, `dynamic=1:dither=1`, `dynamic=1:chroma=0`, sans `dynamic`, `curve=bt2390`, `trc=hlg`, `gather=1` et `gather=0` ;
- sorties : yuv420p et NV12. En NV12, le nouveau filtre écrit l'image lui-même, l'ancien passe par `format=nv12` (swscale) : mêmes octets.

48 empreintes distinctes, aucune vide. La voie AVX2 ne change donc pas d'image.

**Temps** (`peak=…:dynamic=1`, sortie nulle, 4 rondes alternées, la première écartée, médiane de 3 ; lancées à la suite, boîtier à 55-66 °C au départ) :

| | 0064, 1 fil | nouveau, 1 fil | 0064, 4 fils | nouveau, 4 fils |
|---|---|---|---|---|
| Interstellar, sortie yuv420p | 2,742 s | 2,723 s (−0,7 %) | 0,944 s | 0,945 s |
| Interstellar, sortie NV12 | 2,789 s | **2,724 s (−2,3 %)** | 1,000 s | **0,947 s (−5,3 %)** |
| Forrest, sortie yuv420p | 2,045 s | 2,032 s (−0,6 %) | 0,718 s | 0,729 s |
| Forrest, sortie NV12 | 2,077 s | **2,031 s (−2,2 %)** | 0,757 s | **0,715 s (−5,5 %)** |

La lecture et le décodage du fichier d'entrée sont compris dans ces temps. En yuv420p, le gain sur un fil vient de `measure_slice` en SSE2 ; à 4 fils, l'écart reste dans le bruit. En NV12 (la chaîne hybride), on gagne la conversion de swscale. Sur le N100, le serveur ne prend pas cette voie : la carte fait les tons.

#### La chaîne de la carte, FFmpeg seul

Les commandes des deux serveurs, relevées dans `/proc` pendant une lecture (`capture_cmd.py`), rejouées sans `-readrate` sur 30 s du fichier. Environnement relevé, pilotes pointés vers le FFmpeg essayé, `HOME` gardé par variante (cache de Mesa chaud). Rondes alternées, la première écartée, médiane des autres. Avant chaque passe : boîtier sous 50 °C et machine au repos. Mesures : durée, premier segment (apparition de `seg00000.m4s`), processeur, temps du moteur vidéo (`drm-engine-video` de `fdinfo`).

**Un spectateur** (3 passes gardées) :

| | 1.0.0 | maintenant |
|---|---|---|
| Forrest 4K HDR10 → 1920×802 | 3,98 s (7,53×) · 0,37 s · 3,51 s de processeur | **4,21 s (7,12×), +5,8 %** · 0,37 s · 3,75 s |
| Interstellar 4K HDR10 → 1080p | 5,42 s · 0,42 s · 7,01 s | 5,44 s · 0,42 s · 6,98 s |
| Heart 4K SDR → 1920×800 | 3,74 s · 0,26 s · 4,72 s | 3,74 s · 0,26 s · 4,70 s |

**Le surcoût de Forrest vient de `chroma=1`** sur Vulkan. Même mesure, 3 passes gardées :
- 1.0.0 : 3,98 s ;
- nouveau FFmpeg avec `chroma=0` : 4,04 s ;
- nouveau FFmpeg tel quel : 4,25 s ;
- FFmpeg de la 1.0.0 avec la commande du nouveau serveur : 3,98 s.

`chroma=1` coûte donc 5 % sur Forrest seul, et le reste du nouveau FFmpeg 1,5 %. C'est un changement d'image voulu (chrominance bien placée), pas une régression à corriger. Interstellar et Heart ne bougent pas.

**Au plafond** (n copies ensemble, vitesse de la plus lente, 2 passes gardées) : rien ne change.

| | 1.0.0 | maintenant | moteur vidéo, pour 30 s de film |
|---|---|---|---|
| 7 Forrest | 1,107× | 1,107× | 26,4-26,5 s |
| 5 Interstellar | 1,12× | 1,13× | 26,0-26,2 s |
| 8 Heart | 1,04× | 1,04× | 28,2 s |

Le moteur vidéo (`vcs0`) reste la limite, plein à 97-98 %. Les tons de `chroma=1` passent par le moteur de rendu : ils ne coûtent rien au plafond.

#### Le serveur de bout en bout

`banc_portable.py` (sa copie dans `~/v3`, port 8197). Les deux serveurs alternent : une passe de chauffe chacun, écartée, puis trois passes chacun, chacun redémarré à chaque passe. Plage sur les 3 passes, 1.0.0 → maintenant :

| Extrait | Premier segment | 30 s depuis la demande | Saut (médiane) | Processeur pendant t30 | Mémoire des programmes |
|---|---|---|---|---|---|
| Heart 4K SDR | 0,25-0,28 → 0,27-0,28 s | 3,74-3,75 → 3,73-3,76 s | 0,26-0,27 → 0,26-0,27 s | 4,5-4,7 → 4,5-4,7 s | 62-63 → 62 Mo |
| Interstellar 4K HDR10 | 0,39-0,42 → 0,40 | 5,41-5,46 → 5,40-5,46 | 0,52 → 0,52-0,53 | 7,0-7,2 → 6,9-7,4 | 89 → 88-89 |
| Forrest 4K HDR10 | 0,33-0,36 → 0,37 | 3,99-4,01 → **4,16-4,18** | 0,46-0,47 → 0,47-0,48 | 3,6-3,7 → 3,7 | 74 → 74 |
| L'Odyssée HDR10 IMAX | 0,39-0,40 → 0,39-0,40 | 5,08-5,12 → **5,35-5,40** | 0,88-0,89 → 0,89-0,91 | 4,1-4,4 → 4,3-4,6 | 88-89 → 88 |
| L'Odyssée DV 8.1 IMAX | 0,36-0,40 → 0,39-0,41 | 5,28-5,34 → 5,29-5,31 | 0,56-0,57 → 0,54-0,55 | 6,4-6,5 → 6,2-6,4 | 92 → 92 |
| Parfaits 1080p (son seul) | 0,20 → 0,19 | 1,08-1,09 → 1,07-1,08 | 0,23-0,24 → 0,23-0,24 | 2,4 → 2,4-2,5 | 14 → 13-14 |

Boîtier à 47-50 °C au départ, 51-70 °C au plus chaud. Deux films HDR10 prennent 4 à 5 % de plus pour leurs 30 premières secondes : c'est `chroma=1`, comme plus haut. Le Dolby Vision ne bouge pas, ni le reste. Face à Jellyfin QSV (banc du 2026-11-30, 20:50, non refait), ProtoFlix reste devant partout depuis la demande : Forrest 4,16-4,18 s contre 4,79-4,82 s, L'Odyssée HDR10 5,35-5,40 s contre 5,81-5,88 s.

#### Plusieurs spectateurs : la libération et le prêt des places sur le N100

**Le banc :** `spect.py` joue comme un lecteur.
- **La lecture :** à 1× dès le premier segment, 30 s chargées d'avance au plus, sa position envoyée toutes les 5 s (`PUT …/progress`). Une attente est comptée quand la seconde suivante manque.
- **Les spectateurs :** 12, un toutes les 30 s, sur 6 comptes de 2 appareils (`MaxConversionsPerAccount`). Films en alternance Forrest, Interstellar, Heart, chacun refait 8 fois bout à bout sans réencoder (16 à 17 min). Chaque spectateur regarde 15 min.
- **Les relevés :** `mon.py` relève toutes les 2 s la mémoire libre (`MemAvailable`), le dossier des conversions, les secteurs écrits, l'occupation du moteur vidéo et la température. Le journal du serveur donne les places rendues, prêtées et reprises.
- **Les essais :** la 1.0.0 (pause à 60 s d'avance), puis le nouveau serveur avec l'avance réglée à 10 min (le défaut) et à 2 min (le minimum). La libération ne se coupe pas : le prêt à 84 s d'avance joue quel que soit le réglage. La 1.0.0 sert donc de « sans ».

| Essai | Servis | Spectateurs qui attendent | Attente totale | Premier segment | Mémoire prise au plus | Dossier au plus | Écrit | Moteur vidéo, moyenne |
|---|---|---|---|---|---|---|---|---|
| 1.0.0 | 6 / 12 | 1 (0,2 s) | **0,2 s** | 0,31-0,75 s | 2,05 Go | 4,6 Go | 5,3 Go | 74 % |
| Nouveau, 10 min | 9 / 12 | **7, de 33 à 245 s chacun** | **1 150 s** | 0,34-1,16 s | 2,58 Go | 5,6 Go | 7,0 Go | 91 % |
| Nouveau, 2 min | 8 / 12 | **4, de 113 à 234 s chacun** | **671 s** | 0,36-1,14 s | 2,38 Go | 5,0 Go | 6,0 Go | 90 % |
| Avec le correctif (sustainsOneMore, 1,2×), 10 min | 8 / 12 | **2, 480 et 590 s** | **1 074 s** | 0,32-1,17 s | 2,41 Go | 5,4 Go | 6,1 Go | 84 % |
| Avec le correctif (sustainsOneMore, 1,2×), 2 min | 8 / 12 | **4, de 19 à 331 s chacun** | **721 s** | 0,35-1,15 s | 2,29 Go | 4,7 Go | 5,8 Go | 89 % |
| Sans libération sur une carte à moteur partagé (`releases`), 10 min | 6 / 12 | **aucun** | **0 s** | 0,35-0,60 s | 1,87 Go | 4,6 Go | 5,3 Go | 69 % |
| Budget du moteur (parts réservées, place mesurée), 10 min, 15 min chacun | **7 / 12** | **3, de 0,7 à 2,2 s chacun** | **3,7 s** | 0,41-1,73 s | 2,33 Go | 5,7 Go | 6,4 Go | 87 % |
| Budget du moteur, 10 min, 8 min chacun | **7 / 12** | **3, de 0,7 à 2,0 s chacun** | **3,5 s** | 0,40-1,69 s | 2,33 Go | 3,2 Go | 3,8 Go | 70 % |

Boîtier à 40-54 °C au départ, 71-73 °C au plus chaud, processeur à 1,4-1,7 cœur en moyenne. Les spectateurs refusés le sont à la création (503 `resources_exhausted`).

**Sur le N100, le prêt fait attendre les spectateurs.** Journal de l'essai à 10 min :
- 8 places prêtées, toutes à 84-130 s d'avance ;
- 8 reprises, **toutes à 0 s d'avance** : le lecteur avait déjà rattrapé la conversion arrêtée ;
- 8 alertes « finds no place on the card again ».

À 2 min, 14 places sont rendues (dont 11 prêtées), il y a 13 reprises et 7 alertes.

**Pourquoi :** sur la RTX 3050 du portable, la limite était la mémoire de la carte, et 8 conversions y allaient chacune à 1,56× : une conversion arrêtée retrouvait vite un prêteur. Sur le N100, la place est un temps de moteur vidéo (`n100.go`), et la carte pleine ne fait qu'environ 1,1× par conversion. Ce qui se passe :
- un nouveau spectateur entre en prenant la place d'un prêteur ;
- le budget de la carte est alors dépassé dès que le prêteur doit reprendre ;
- personne ne regagne 84 s d'avance à 0,1 s par seconde : la reprise attend, et son lecteur s'arrête.

La 1.0.0, elle, refuse le 7ᵉ (part 1,012 > 1) et laisse les 6 autres tranquilles.

**Pas de correction ici** (code non touché). Pistes, à décider :
- ne pas prêter là où la place est un débit (le modèle par part du N100, et sans doute toute carte dont la limite n'est pas la mémoire) ;
- ou ne prêter que si la somme des parts, prêteurs repris compris, tient dans le budget.

En attendant, sur un N100, la 1.0.0 sert mieux que `main` quand la carte est pleine.

##### Le correctif du prêt (`sustainsOneMore`), même banc

Le correctif (non commité, arbre de travail sur `7b0b6fa3`) : `lender()` refuse de prêter là où la place est un temps de moteur (`sharesEngine`), si les vitesses des conversions de la chaîne, additionnées puis partagées une fois de plus, tombent sous 1,2×. Serveur compilé depuis cet arbre (`1.0.0-n100fix-7b0b6fa3`), notre FFmpeg neuf (`9151d1dd07551e40-amd64`), mêmes films, mêmes arrivées, mêmes durées, base neuve copiée de `~/cmp/pf-data`.

| Essai | Servis | Spectateurs qui attendent | Attente totale | Premier segment | Mémoire prise au plus | Dossier au plus | Écrit | Moteur vidéo, moyenne |
|---|---|---|---|---|---|---|---|---|
| Correctif, 10 min | 8 / 12 | **2, 590 s et 480 s** (4 autres 0,7-1,2 s) | **1 073 s** | 0,32-1,17 s | 2,41 Go | 5,4 Go | 6,1 Go | 84 % |
| Correctif, 2 min | 8 / 12 | **4, de 19 à 331 s** (2 autres 0,2-0,7 s) | **721 s** | 0,35-1,15 s | 2,29 Go | 4,7 Go | 5,8 Go | 89 % |
RELEASE_OFF_ROW

Boîtier 45-72 °C (10 min) et 51-69 °C (2 min), processeur 1,5-1,6 cœur en moyenne. Spectateurs 8 à 11 refusés à la création (503 `resources_exhausted`).

**Le correctif ne suffit pas : il y a encore des prêts et des alertes à pleine charge.**
- **À 10 min :** 2 prêts, à 17:14:08 et 17:14:38, soit à l'arrivée des 7ᵉ et 8ᵉ spectateurs, à 130 s et 118 s d'avance. Puis 2 alertes « finds no place on the card again » (17:15:58, 17:16:13, à 20-23 s d'avance). Une seule reprise, à 17:24:35 et à 0 s d'avance, sans prêteur (`lent:false`) : une place s'est libérée quand une conversion a fini son film. L'autre prêteur (Forrest du spectateur 0, arrêté à 310 s) **ne reprend jamais** : son lecteur attend 590 s, jusqu'à la fin de ses 15 min.
- **À 2 min :** 1 prêt (17:35:18, 116 s d'avance), 8 places rendues « ahead » et 5 alertes. Plusieurs places rendues à 120 s d'avance sont reprises 2 à 4 s plus tard « à 0 s d'avance » (17:41:43 puis 17:41:46, 17:42:43 puis 17:42:45, 17:45:33 puis 17:45:35, 17:45:51 puis 17:45:55) : l'avance lue à la reprise n'est pas celle lue à l'arrêt, à regarder.

**Pourquoi le contrôle laisse passer** (lecture du code, `release.go`) :
- les conversions dont la vitesse n'est pas encore connue sont laissées de côté. Le spectateur qui vient d'entrer ne compte donc pas au 2ᵉ prêt, 30 s après le 1ᵉʳ ;
- un prêteur déjà arrêté (`parked`, `lent`) ne compte pas non plus, alors qu'il reviendra. Au 2ᵉ prêt, il faudrait partager entre n + 2, pas n + 1 ;
- à l'arrivée du 7ᵉ, les 6 conversions en cours vont encore vite (rattrapage de l'avance au départ), et la moyenne passe 1,2×. Sur la carte pleine, elle retombe vers 1,1×.

Pistes : compter les prêteurs arrêtés et les conversions sans vitesse connue (avec la vitesse moyenne des autres) dans le partage. Ou, plus simple, ne jamais prêter là où `sharesEngine`.

L'estimation de la politique (`GET /api/v1/admin/transcoding/policy`) annonce 12 spectateurs 4K sur ce N100 (`measured:false`). Le banc en sert 6 à 8.

**Avec le correctif (sustainsOneMore, 1,2×), même jour, 17:11 et 17:31.** Le serveur de l'arbre de travail (7b0b6fa3 et `release.go` non validé), construit comme plus haut, même FFmpeg (9151d1dd), mêmes films, mêmes comptes. Sur une carte où la place est un temps de moteur, une conversion ne prête sa place que si les vitesses des conversions en cours, additionnées puis partagées une fois de plus, restent à 1,2× ou plus. Boîtier à 45-51 °C au départ, 69-72 °C au plus chaud, processeur à 1,5-1,6 cœur en moyenne.

**Ce n'est pas un gain.**
- **À 10 min :** 2 places prêtées (à 118 et 130 s d'avance), au lieu de 8. Mais les 2 prêteurs ne retrouvent pas de place (2 alertes, à 20 et 23 s d'avance). Leurs lecteurs s'arrêtent 480 et 590 s ; l'un ne repart pas avant la fin. 8 servis au lieu de 9, attente totale 1 074 s au lieu de 1 150 s.
- **À 2 min :** 9 places rendues, dont 1 prêtée, 8 reprises, 5 alertes. 8 servis, 721 s d'attente au lieu de 671 s.
- La 1.0.0 reste devant : 6 servis, 0,2 s d'attente.

**Pourquoi le seuil ne retient pas :**
- **La vitesse lue est une moyenne depuis le départ.** C'est le `speed=` de `-progress`. Au moment des 2 prêts, 6 conversions tournaient et le moteur vidéo était déjà plein à 98-99 % (`mon.py`). Les conversions récentes gardaient la vitesse de leurs premières minutes, plafonnée par `-readrate 1.5` : la somme partagée en 7 passait encore 1,2×.
- **Le contrôle joue aussi à la reprise.** `reclaim` appelle `lender` : un échange de place (un prêteur repart, un autre s'arrête) ne fait pas une conversion de plus, mais le seuil le refuse dès que la carte est pleine.
- **À 2 min, les places rendues « en avance » (`why: ahead`) entrent sans contrôle.** 1 seul prêt, et pourtant 8 spectateurs servis sur 6 places : les nouveaux prennent les places rendues, et les reprises ne trouvent plus rien.

Les journaux et relevés sont dans `~/v3/notes` (`*-fix12-10min*`, `*-fix12-2min*`).

**Sans libération sur une carte à moteur partagé (`releases`), même jour, 18:36.** Le contrôle de vitesse est retiré. Là où la place est un temps de moteur (`m.costed`, ou une chaîne avec `Hardware.EncodeCost`), aucune conversion n'est libérable : rien ne s'arrête en avance, rien n'est prêté. Serveur de l'arbre de travail (7b0b6fa3 et `release.go`, `manager.go` non validés), construit comme plus haut, même FFmpeg (9151d1dd), mêmes films longs refaits, données neuves copiées de `~/cmp/pf-data`, 6 comptes neufs, avance à 10 min. Boîtier à 44 °C au départ, 66 °C au plus chaud, processeur à 1,4 cœur en moyenne.
- **6 servis sur 12, aucune attente** (0 s). Les 6 suivants sont refusés à la création (503 `resources_exhausted`), comme avec la 1.0.0.
- **Journal :** aucune place rendue, prêtée ou reprise, aucune alerte « finds no place ».
- **Face à la 1.0.0** (6 / 12, 0,2 s) : même résultat. Le premier segment, la mémoire, le dossier et l'écrit sont du même ordre. Le moteur vidéo est à 69 % en moyenne contre 74 %.

Sur un N100, `main` sert donc de nouveau comme la 1.0.0. Journaux et relevés : `~/v3/notes/*-norel12-10min*`.

**La libération au budget du moteur, 2026-12-10, 02:08 et 02:40.** Branche `claude/n100-partage` (d27210d4, sur 273b3734), construite comme plus haut, même FFmpeg (`~/v3/ffnew`), mêmes films longs, données neuves copiées de `~/cmp/pf-data` à chaque essai, 8 comptes neufs, mode équilibré, avance à 10 min. La règle (`release_engine.go`) : une conversion arrêtée en avance garde sa part du moteur réservée ; un nouveau spectateur n'entre que si les parts en cours, celles arrêtées et la sienne tiennent ; rien n'est prêté, la reprise ne demande rien à personne et se fait à 70 % de l'avance. Le budget vaut 1 (le modèle `n100Cost`) jusqu'à ce que le moteur soit mesuré plein : somme des parts fois la vitesse des 20 dernières secondes, gardée à 1,03× (`enginePace`), bornée entre 0,9 et 1,08. Boîtier à 52 °C (15 min) et 44 °C (8 min) au départ, 74-75 °C au plus chaud, processeur à 1,5 cœur en moyenne.
- **7 servis sur 12, mais 3 attendent** : les 5ᵉ, 6ᵉ et 7ᵉ arrivés, 2 à 9 arrêts de 0,2 à 0,3 s chacun, 3,5 à 3,7 s en tout. Les deux durées donnent les mêmes attentes, à 0,2 s près : elles viennent des premières minutes, quand le 7ᵉ entre et que les derniers venus n'ont que 30 à 60 s d'avance.
- **Le moteur mesuré :** 1,11 au premier relevé (3 min, juste avant le 7ᵉ, limite 1,076), puis 1,05-1,07 avec 7 (limite 1,02-1,04). Vers la fin, il tombe à 0,98-1,00 : les 7 tournent alors un peu sous le temps réel, et seule l'avance des premiers les couvre. Le 7ᵉ (Forrest) fait 1,012 de parts ; aucun 8ᵉ n'entre (1,19 avec Interstellar, 1,14 avec Heart).
- **Aucune place rendue, prêtée ni reprise** : à 1,05× sur la carte pleine, personne n'atteint 10 min d'avance en 15 min. Le gain vient de la place mesurée, pas de la libération.
- **Face à 6 / 12 sans attente :** un spectateur de plus, au prix de 3,5 s d'arrêts courts répartis sur 3 spectateurs. Ce n'est pas « personne n'attend ». Pour ce mélange de films, la limite sans attente reste 6 ; 7 est au bord (le moteur varie de 0,98 à 1,11 selon les scènes), 8 hors d'atteinte. Une marge de 1,10 au lieu de 1,03 redonne 6.

Journaux et relevés : `~/v3/notes/*-share12-15min*`, `*-share12-8min*`.

#### Les points « reste à vérifier sur le N100 »

**Les fils de la chaîne du processeur.** La commande du serveur sur le processeur a été relevée en cachant la carte au serveur : une enveloppe de FFmpeg met `LIBVA_DRIVER_NAME` et les chemins de Vulkan et de QSV sur des dossiers absents, et la détection retombe sur x264. La commande relevée : décodeur 2 fils, filtres 2 fils, `-skip_loop_filter noref`, x264 4 fils ; `superfast` pour le HDR10, `veryfast` avec `subme=3` pour Heart.

Rejouée avec le FFmpeg de la 1.0.0, 20 s, 4 rondes alternées, la première écartée, médiane de 3. Boîtier sous 50 °C au départ, 79-89 °C au plus chaud, cœurs à 2,81-2,84 GHz en moyenne :

| Variante | Interstellar 4K HDR10 : durée · processeur | Heart 4K SDR : durée · processeur |
|---|---|---|
| Le serveur (décodeur 2, filtres 2, x264 4) | 12,37 s · 46,5 s | 16,09 s · 60,4 s |
| x264 2 fils (l'ancien réglage) | 12,36 s · 46,3 s | 16,62 s · 59,6 s (+3,3 %) |
| x264 automatique (6) | 12,39 s · 46,5 s | 16,10 s · 60,3 s |
| Décodeur et filtres automatiques | 12,30 s · 47,3 s | 16,00 s · 61,4 s |
| Décodeur 4, filtres 2 | 12,43 s · 46,6 s | 15,92 s · 61,3 s (−1,1 %) |

- **x264 à 4 fils (un par cœur) est le bon choix :** 3,3 % plus rapide que 2 fils sur Heart, égal sur Interstellar.
- **Le décodeur à 2 fils ne coûte presque rien** sur le N100. À 1 % près en durée, il économise 1,6 à 1,7 % de processeur. Les 4 cœurs sont pleins dans tous les cas (3,7 cœurs), si bien que seule la somme du travail compte. Les deux réglages restent.
- Une première série, chronométrée à 0,5 s près par erreur, a été refaite et écartée.

#### Les codecs que la carte décode, avec notre FFmpeg et notre pilote

Nouveau FFmpeg, `LIBVA_DRIVERS_PATH` et `ONEVPL_SEARCH_PATH` sur ses propres dossiers (l'environnement du serveur), iHD 26.3.5. Décodage seul vers une sortie nulle, `-hwaccel vaapi -hwaccel_output_format vaapi` (une image que la carte ne sait pas décoder fait échouer la commande), face au processeur à 4 fils. 3 passes, médiane. Puis chaque fichier lu par le serveur (client web 1080p H.264 8 bits) : chaîne relevée dans `/proc`, premier segment et 10 s servies.

| Source | Carte | Carte : vitesse | Processeur : vitesse | Par le serveur |
|---|---|---|---|---|
| H.264 1080p High | oui | 22× | 11,6× | vidéo copiée (seul le son DTS est converti) : 0,25 s |
| H.264 3840×1600 (fait par `h264_vaapi`) | oui | 8,9× | 4,7× | carte → `h264_qsv`, 0,36 s, 10 s en 1,76 s |
| HEVC 8 bits 4K | oui | 9,3× | 5,2× | carte → `h264_qsv`, 0,34 s |
| HEVC 10 bits 4K HDR10 | oui | 8,9× | 4,0× | carte, tons Vulkan → `h264_qsv`, 0,43 s |
| HEVC 12 bits 4:2:0 1920×800 (fait par `libx265`) | **oui** | 47× | 18× | **processeur** (`zscale` puis `h264_vaapi`, `video_codec_unsupported`), 0,25 s |
| VP9 profil 0 1080p | oui | 39× | 11,5× | carte → `h264_qsv`, 0,25 s |
| VP9 10 bits | non essayé | | | aucun encodeur VP9 dans notre FFmpeg pour en faire un |
| AV1 10 bits 4K | oui | 11,2× | 3,3× | carte → `h264_qsv`, 0,36 s |
| AV1 8 bits | non essayé | | | ni libaom ni SVT-AV1 dans notre FFmpeg |
| MPEG-2 576i | oui | 146× | 100-110× | carte, désentrelacé par `deinterlace_vaapi` → `h264_qsv`, 0,13 s |
| VC-1 | non essayé | | | FFmpeg n'a pas d'encodeur VC-1, et aucun extrait sur le N100 |

- **La détection du serveur** (`chain found`) annonce : `decode_h264, decode_hevc, decode_hevc10, decode_av1, decode_vp9, decode_vp9_10, decode_mpeg2, decode_interlaced, keep_hdr10, card_tones, card_tones_dovi, encode_hevc, encode_hevc_any_rate`, 8 conversions au plus.
- **Il manque le HEVC 12 bits,** que la carte décode pourtant à 47× sans erreur : le serveur le décode au processeur. C'est un gain possible : une sonde de plus à la détection.
- **Pas de décodeur QSV** dans notre FFmpeg (`h264_qsv` et les autres ne sont que des encodeurs). Le décodage passe par VA-API, puis `hwmap` vers QSV pour l'encodeur, comme prévu.
- **Encodeurs** (240 images 1080p de `testsrc2`, 8 Mb/s, basse consommation) : `h264_vaapi` 1,07 s, `hevc_vaapi` 1,07 s, `h264_qsv` 1,08 s, `hevc_qsv` 1,18 s. La mire, faite par le processeur, borne sans doute ces temps. `vp9_vaapi`, `av1_vaapi`, `mjpeg_vaapi`, `mpeg2_vaapi`, `vp9_qsv`, `av1_qsv` et `mjpeg_qsv` sont absents de notre construction. Le N100 n'a de toute façon pas d'encodeur AV1.

#### Ce qui reste sur le N100

- **La libération et le prêt des places sur une carte limitée par son débit,** ci-dessus : le seuil à 1,2× (`sustainsOneMore`) ne suffisait pas. Désormais (`releases`, pour la 1.1.0), une carte à moteur partagé ne libère ni ne prête aucune place : 6 servis sur 12 sans attente, comme la 1.0.0. Les places restent fixes : plus de spectateurs sur le N100 demanderait une vitesse récente des conversions, pas la moyenne depuis le départ. `~/v3/norel`, `ffnew`, `data-norel` et `acc-norel.json` gardés ; films longs à refaire.
- **La sonde HEVC 12 bits.**
- **VP9 10 bits, AV1 8 bits et VC-1 :** à essayer avec des extraits faits ailleurs.
- **Jellyfin** n'a pas été relancé. Ses chiffres sont ceux du 2026-11-30.

Les notes, les scripts (`spect.py`, `mon.py`, `gpucmd.py`, `cputhreads.py`, `tone.sh`, `codecs.sh`, `codecplay.py`) et les résultats bruts sont dans `~/v3/notes` sur le N100 (avec les essais du correctif et de `releases`). Les films longs ont été effacés ; les serveurs essayés, le nouveau FFmpeg et les données de test (220 Mo en tout dans `~/v3`) sont gardés pour refaire le banc.

## Windows : notre FFmpeg sur la tour (2026-12-06)

**La question.** Sous Windows, le serveur prenait jusqu'ici le FFmpeg 9.0.2 de winget (gyan.dev). Notre FFmpeg n'avait jamais été construit que pour Linux. Le but : le construire pour Windows, vérifier qu'il donne les mêmes images et le même son que sous Linux, puis le rendre aussi rapide que possible pour l'usage de ProtoFlix, sans rien perdre en qualité.

**La machine :** la tour de développement.
- Ryzen 7 5700G (8 cœurs Zen 3, 16 fils, AVX2, iGPU Vega 8), 15 Go de mémoire ;
- GTX 1080 (Pascal : NVENC de 6e génération, H.264 et HEVC sans images B en HEVC ; NVDEC jusqu'au HEVC 10 bits), pilote 582.78 ;
- Windows 11 Famille 26300, alimentation telle quelle.

**La construction : `build-windows.sh`.**
- **Les outils :** MSYS2 (installé par winget), son environnement UCRT64 : gcc 16.2, nasm, cmake, meson, clang 23 pour le PTX des filtres CUDA, glslang pour les shaders Vulkan. La liste des paquets est en tête du script.
- **Les mêmes sources que Linux :** les versions et les sommes sont lues dans `build.sh` (FFmpeg 9.1 vérifié par sa signature, dav1d 1.5.5, x264, chromaprint 1.6.2, nv-codec-headers 11.1.5.4, en-têtes Vulkan 1.4.335), avec tous nos correctifs, filtres et composants (`components.sh`).
- **Un seul programme, sans DLL à côté :** tout est lié en statique. `ffmpeg.exe` ne demande que des DLL de Windows (noyau, CRT universelle, Winsock, Schannel, COM). Le script le vérifie, et vérifie aussi l'ASLR (avec haute entropie) et la DEP. 52 Mo pour `ffmpeg.exe`, contre 228 Mo pour celui de winget.
- **Ce qui change par rapport à Linux :**
  - **TLS :** Schannel, celui de Windows, au lieu d'OpenSSL. Toujours présent, mis à jour par Windows Update, rien à livrer.
  - **Le matériel :** NVDEC, NVENC et nos filtres CUDA comme sous Linux. VA-API, V4L2 et les blocs du Pixel n'existent pas sous Windows. À leur place : D3D11VA, D3D12VA et DXVA2 pour décoder sur toute carte, AMF pour les encodeurs AMD (avec `vpp_amf` et `hevc_amf` en plus). Vulkan se charge au lancement, comme sous Linux.
  - **`--disable-autodetect` :** seul ce qui est nommé est lié. Aucune bibliothèque de la machine de construction n'entre par hasard.
  - **x265, zimg et Vorbis** sont ceux de MSYS2, liés en statique, comme ceux de Debian sous Linux. Le `x265.pc` de MSYS2 demande `libgcc_s`, qui définit deux fois `_Unwind_Resume` en statique : le script en écrit une copie sans.
  - **LAME 3.100** est construit ici, sans son décodeur : le LAME 4.0 de MSYS2 tire mpg123 pour ce décodeur, que FFmpeg n'appelle jamais. C'est la version que Debian 12 donne à `build.sh`.
  - **chromaprint** en statique demande `CHROMAPRINT_NODLL` sous Windows.
- **Durée :** 12 minutes sur la tour, dont 5 pour le `configure` de FFmpeg (les processus de MSYS2 sont lents à lancer). `REUSE_DEPS=1` reprend les bibliothèques déjà construites.

**Les extraits :** ceux du kit (`bench/kit`), 30 s chacun, des mires générées (aucun film) : HEVC 4K HDR10 avec E-AC-3 5.1, HEVC 4K HLG, HEVC 4K SDR 8 bits avec AC-3 5.1, H.264 1080p avec DTS 5.1.

### Les mêmes images et le même son que sous Linux

Comparaison avec la construction Linux actuelle (même HEAD, construite dans Docker `debian:12`, lancée dans un conteneur sur la tour). Empreintes `framemd5` de chaque image ou de chaque bloc de son.

**Identiques au bit près :**
- décodage HEVC 10 bits 4K (HDR10), HLG, HEVC 8 bits, H.264 1080p ;
- `zscale` puis `tonemap_protoflix` en voie C (`simd=0`) ;
- x264 veryfast 1080p, 8 fils ;
- AAC `twoloop` ;
- décodage DTS et E-AC-3 vers PCM.

**Presque identiques :**
- **`tonemap_protoflix`, voie AVX2 :** 5 octets sur 149 millions diffèrent, chacun d'une unité (PSNR Y 125 dB). gcc 16 (MSYS2) et gcc 12 (Debian) ne fusionnent pas les mêmes multiplications-additions. Invisible.
- **AAC `nmr` :** le flux diffère à partir de 18 s environ. Mais une fois décodé, l'écart ne dépasse pas −127,6 dBFS (moyenne −166 dB) : en dessous de ce que 16 bits peuvent porter. Le même son.

**`TestToneTableInAConversion`**, qui échouait avec le FFmpeg 9.0.2 de winget : la cause n'était pas FFmpeg. Le chemin de la table de tons était échappé deux fois dans `-vf`, ce qui casse les chemins Windows (`C:\…`). Déjà corrigé sur main (5610cc97). Le test passe avec winget comme avec le nôtre.

### Vitesse : le nôtre, winget et Linux

`bench/windows.sh` mesure chaque ligne 3 ou 4 fois après une passe à froid écartée, et garde la meilleure. Les cas :
- décodage seul, 16 fils, 30 s ;
- `tonemap_protoflix` sur 480 images 1080p, 1 fil puis 16 ;
- x264 veryfast 1080p à 8 Mb/s, `subme=1` ;
- la chaîne processeur HDR10 4K vers 1080p (zscale, tons, x264), vidéo seule ;
- AAC `nmr` 5.1 vers stéréo à 192 kb/s.

**Face à winget** (meilleur de 2 passes, 3 mesures chacune, tour au calme) :

| Cas | winget 9.0.2 | nôtre |
|---|---|---|
| décodage H.264 1080p | 1,01 s | 1,04 s |
| décodage HEVC 10 bits 4K (HDR10) | 5,47 s | 5,37 s |
| décodage HLG 4K | 5,63 s | 5,74 s |
| décodage HEVC 8 bits 4K | 2,77 s | 2,66 s |
| x264 veryfast 1080p | 3,50 s | 3,26 s |

Pour le décodage et x264, les deux se valent, à quelques pour cent (bruit de 5 à 10 %). La différence est ailleurs :
- winget n'a ni `tonemap_protoflix`, ni le codeur AAC `nmr`, ni de NVENC qui marche sur cette carte ;
- sa chaîne HDR passe par la table `lut3d`, d'où 2,35× contre 3,69× pour une conversion (plus haut).

**Face à Linux.** La construction Linux tourne dans un conteneur Docker (WSL 2) sur la même tour, extraits copiés dans `/dev/shm`. On alterne Linux, Windows, Windows, Linux ; 4 mesures par ligne. Résultats, Linux puis Windows :

| Cas | Linux (conteneur) | Windows (nôtre) |
|---|---|---|
| décodage H.264 1080p | 1,11 · 1,11 s | 0,98 · 0,98 s |
| décodage HDR10 4K | 5,22 · 5,13 s | 4,79 · 4,68 s |
| décodage HLG 4K | 5,32 · 5,31 s | 4,94 · 4,96 s |
| décodage HEVC 8 bits 4K | 2,61 · 2,59 s | 2,30 · 2,29 s |
| tons, 1 fil | 3,88 · 3,87 s | 4,12 · 4,16 s |
| tons, 16 fils | 1,04 · 1,00 s | 0,89 · 0,96 s |
| x264 veryfast | 3,42 · 3,41 s | 3,01 · 2,99 s |
| chaîne processeur | 8,51 · 8,49 s | 7,94 · 8,01 s |
| AAC nmr | 0,38 · 0,38 s | 0,23 · 0,23 s |

- Windows natif va de 6 à 12 % plus vite que le conteneur : celui-ci tourne dans la machine virtuelle de WSL 2. Ce n'est pas une mesure de Linux sur la tour.
- Seul le filtre de tons à 1 fil est 6 % plus lent sous Windows. gcc 16 pour mingw range des registres ymm sur la pile dans la boucle AVX2 (environ 1 000 `vmovups`), ce que gcc 12 pour Linux ne fait pas. Cause probable, non vérifiée : sous Win64, xmm6 à xmm15 doivent être préservés par la fonction appelée, et gcc pour mingw ne sait pas aligner la pile sur 32 octets. clang n'a pas ce défaut (−9 %, plus bas). Dans la chaîne entière, l'écart disparaît.

### Le compilateur et ses options : rien ne vaut la peine

Six variantes ont été construites. Chacune ne diffère de la base que par une chose :
- **base :** gcc 16.2, `-O3` ;
- **znver3 :** `-march=znver3` ;
- **v3 :** `-march=x86-64-v3` ;
- **lto :** `--enable-lto` ;
- **pthreads :** les fils winpthreads au lieu de ceux de Win32 ;
- **clang :** clang 23 (CLANG64), dépendances comprises.

Les variantes -march, LTO et pthreads reprennent les bibliothèques de la base (`REUSE_DEPS=1`). Seul FFmpeg change.

**La mesure** (`ab.sh`). Les variantes sont lancées tour à tour dans chaque manche, dans un ordre qui tourne d'une manche à l'autre : la dérive de la machine (navigateur, Discord ouverts) frappe toutes les variantes de la même façon. 8 manches. Une première série en passes séparées donnait ±20 % de bruit : elle est écartée.

Ce qui est mesuré :
- décodage HDR10 4K, 16 fils ;
- `tonemap_protoflix` seul sur 96 images 1080p P010 (déjà décodées, lues d'un fichier), 1 fil ;
- x264 1080p veryfast ;
- la chaîne processeur du serveur, vidéo seule ;
- AAC nmr 5.1 vers stéréo.

Résultats en millisecondes, minimum / médiane :

| Variante | Décodage | Tons, 1 fil | x264 | Chaîne | AAC |
|---|---|---|---|---|---|
| base (gcc -O3) | 4 736 / 4 841 | 1 178 / 1 201 | 2 739 / 2 783 | 7 938 / 8 074 | 228 / 231 |
| znver3 | 4 718 / 4 784 | 1 143 / 1 199 | 2 728 / 2 791 | 7 874 / 7 983 | 225 / 233 |
| x86-64-v3 | 4 744 / 4 815 | 1 149 / 1 189 | 2 743 / 2 782 | 7 907 / 8 003 | 226 / 235 |
| LTO | 4 728 / 4 813 | 1 174 / 1 192 | 2 727 / 2 798 | 7 971 / 8 156 | 228 / 233 |
| pthreads | 4 736 / 4 819 | 1 170 / 1 180 | 2 756 / 2 797 | 7 929 / 8 059 | 229 / 240 |
| clang 23 | 4 687 / 4 792 | 1 076 / 1 088 | 2 793 / 2 874 | 7 880 / 7 920 | 225 / 236 |

**Lecture.** Tout tient dans 2 %, sauf deux écarts :
- **clang** fait le filtre de tons seul 9 % plus vite. gcc pour mingw range une partie des registres ymm sur la pile dans `tonemap_rows_avx2` : environ 1 000 `vmovups`. Mais clang perd 3 % sur x264, et la chaîne entière ne gagne que 1 à 2 %, dans le bruit.
- **-march** ne change rien de mesurable. Les parties chaudes sont en assembleur ou en intrinsèques à nous, choisies au lancement selon le processeur. En plus, -march lierait le programme aux processeurs récents.

**Les images :**
- **znver3 et x86-64-v3** changent la voie C du filtre de tons (`simd=0`) : 15 octets sur 75 millions, d'une unité. Ce sont les FMA.
- **clang** change la voie AVX2 : 10 octets sur 149 millions, d'une unité.
- **LTO et pthreads** donnent les mêmes images au bit près.

**Retenu :** gcc `-O3`, sans `-march`, fils Win32. Ce sont les mêmes options que sous Linux. La PGO n'a pas été essayée : elle n'agit que sur le C compilé, et le temps se passe dans l'assembleur et les intrinsèques.

La construction avec clang marche maintenant (si besoin un jour). La voie AVX2 de `aacenc_trellis_protoflix.c` prend la forme de pragma de clang, qui ignorait celle de gcc. Avec gcc, rien ne change.

**Une erreur corrigée en route :** la ligne « tons HLG » de la comparaison passait `hlg=1`, une option qui n'existe pas (`trc=hlg`). Son empreinte était celle du message d'erreur. Refaite avec `trc` auto : la base, znver3, x86-64-v3, LTO et la construction Linux donnent toutes la même empreinte. Les tons HLG sont donc identiques au bit près entre Windows et Linux.

### Le FFmpeg de winget n'a pas NVENC sur cette tour

Le 9.0.2 de winget est construit avec l'API NVENC 13.1, qui demande un pilote 610 ou plus. La GTX 1080 (Pascal) reste sur la branche 580 : pilote 582.78, API 13.0. FFmpeg refuse : « Required: 13.1 Found: 13.0 ». Le serveur, avec winget, ne trouve donc aucune carte : tout passe par le processeur, et la détection plafonne la sortie à 1440p.

Notre construction prend les en-têtes nv-codec 11.1 (comme sous Linux), qui marchent dès le pilote 470. Avec elle, le serveur trouve la carte : `h264_nvenc`, notre filtre de tons CUDA, 6 conversions à la fois au plus.

### Le premier lancement CUDA : 7 s de compilation sans cache

Les filtres CUDA sont livrés en PTX, que le pilote compile à leur chargement. Il garde le résultat dans un cache. Sous Linux, le serveur remplit ce cache une fois, au démarrage, puis en donne une copie à chaque conversion (`cudacache.go`).

Sous Windows, ce mécanisme marche aussi : le cache est rempli avec seulement `CUDA_CACHE_PATH` dans l'environnement. Mais sans cache, chaque conversion recompilait tout le PTX de `scale_cuda` : 3,7 Mo, avec les noyaux de tous les formats (formats rares, RVB, flottants…). Cela prenait 15 à 19 s sur la tour (mesuré pendant des constructions). Le cache manque dans deux cas : avant la fin du préchauffage, et pour toute conversion lancée sans lui.

**Correctif 0098 :** `scale_cuda` est coupé en deux modules.
- Le module principal ne garde que NV12 et P010, dans les deux sens, pour les cinq méthodes, plus les noyaux fusionnés. C'est 403 Ko de PTX.
- Le reste n'est chargé qu'à la première demande d'un noyau absent.
- Images identiques au bit près dans 6 cas, dont les tons CUDA. Une entrée yuv444p charge le second module et marche.
- Sous Linux aussi : `build.sh` avec 0098 (Docker `debian:12`, sans le pilote VA d'Intel ni QSV), lancé dans un conteneur avec la GTX 1080 (`--gpus all`, par WSL 2). `scale_cuda` Lanczos en NV12, P010 et yuv444p (second module), et P010 suivi de `tonemap_protoflix_cuda` : 5 images de `testsrc2` 720p réduites en 360p. Les empreintes sont les mêmes que celles de notre FFmpeg sous Windows, dans les 4 cas.

Démarrage à froid sans cache (`CUDA_CACHE_DISABLE=1`), une image 64×64, tour au calme, 3 passes :

| Ce qui se charge | Temps |
|---|---|
| contexte CUDA et `hwupload` seuls | 159 à 194 ms |
| `scale_cuda` NV12, module principal (0098) | 781 à 846 ms |
| `scale_cuda` P010 et `tonemap_protoflix_cuda` | 809 à 849 ms |
| `scale_cuda` yuv444p : module entier, comme tout lancement avant 0098 | 6 945 à 7 062 ms |

Une conversion lancée sans cache démarre donc 6 s plus tôt avec 0098. Pendant des constructions (machine chargée), l'écart montait à 15 à 19 s.

### Le premier segment

`bench/first-segment.sh`, sans `taskset` (`RUN=env`). Les chaînes sont celles que le serveur donne vraiment, relevées par `TestBanc` avec `BANC_ARGS=1`. Extrait HDR10 4K, vidéo seule, `-readrate 1.5`. Segments fMP4 de 2 s, ou premier segment d'1 s (`-hls_init_time 1`). 3 passes par cas ; ici, de la plus rapide à la plus lente.

| Chaîne | Au début, 2 s | Au début, 1 s | Après saut à 20 s, 2 s | Après saut, 1 s |
|---|---|---|---|---|
| winget 9.0.2, processeur (table de tons `lut3d`) | 1 893 à 1 967 ms | 1 934 à 2 080 ms (*) | 3 483 à 3 560 ms | 3 523 à 3 588 ms (*) |
| nôtre, processeur (`tonemap_protoflix`, x264) | 1 298 à 1 317 ms | 1 027 à 1 086 ms | 1 963 à 2 009 ms | 1 751 à 1 790 ms |
| nôtre, NVIDIA, cache CUDA rempli | 467 à 488 ms | 345 à 412 ms | 976 à 992 ms | 874 à 890 ms |
| nôtre, NVIDIA, sans cache (0098) | 1 159 à 1 164 ms | 1 030 à 1 041 ms | 1 665 à 1 691 ms | 1 553 à 1 564 ms |

(*) Le 9.0.2 de winget ne coupe pas de premier segment d'1 s : ses segments font tous 2 s.

- Sur le processeur, le nôtre sort le premier segment 0,6 à 0,9 s plus tôt que winget, et 1,5 à 1,8 s plus tôt après un saut.
- Sur la carte, avec le cache, il le sort en 0,35 à 0,5 s.
- Le premier cas NVIDIA (1 474 ms) remplissait le cache : il n'est pas compté.

### Plusieurs conversions à la fois

La même conversion HDR10 4K vers 1080p, lancée n fois ensemble. Chaque nombre est la vitesse d'une conversion, en fois le temps réel. La mémoire est relevée toutes les 250 ms sur les processus `ffmpeg` (`memsample.ps1`) : octets privés et ensemble de travail, au plus haut, toutes conversions comptées.

**NVIDIA** (`TestBanc`, `BANC_PARALLEL`). Chaîne du serveur : NVDEC, `scale_cuda` Lanczos vers P010, `tonemap_protoflix_cuda`, `h264_nvenc` p3, avec l'audio E-AC-3 5.1 en AAC :

| n | la plus lente | mémoire privée | ensemble de travail |
|---|---|---|---|
| 1 | 7,11× | 686 Mo | 264 Mo |
| 2 | 3,98× | 1 366 Mo | 528 Mo |
| 3 | 2,72× | 2 051 Mo | 792 Mo |
| 4 | 2,09× | 2 735 Mo | 1 057 Mo |
| 5 | 1,70× | 3 415 Mo | 1 322 Mo |
| 6 | 1,41× | 4 096 Mo | 1 586 Mo |
| 7 | 1,22× | 4 787 Mo | 1 850 Mo |
| 8 | 1,07× | 5 474 Mo | 2 114 Mo |

- Le serveur en permet 6 sur cette carte (`nvidiaEncodesFor` : 6 avant Turing, d'après une mesure en p5 sous Docker). En p3, 7 tiennent encore 1,2× ici. Mais ce sont des mires : il faudra le confirmer sur de vrais films avant de changer la limite.
- La mémoire privée compte les réservations du pilote CUDA. La mémoire vraiment touchée (ensemble de travail) est de 264 Mo par conversion.

**Processeur seul.** Chaîne du serveur : zscale, tons, x264 veryfast CRF 15 plafonné à 8 Mb/s, `-threads 6 -filter_threads 2`. Mesuré avec `TestBanc` pour le nôtre. Pour winget, avec la même commande lancée à la main, puisque `TestBanc` refuse un FFmpeg sans notre filtre ; tons par la table `lut3d` que le serveur écrit (`writeToneTable`, 1000 nits). Le nôtre a aussi été mesuré à la main : mêmes vitesses à 2 % près.

| n | winget 9.0.2 | nôtre | mémoire, winget | mémoire, nôtre |
|---|---|---|---|---|
| 1 | 2,35× | 3,69× | 1 104 Mo | 1 067 Mo |
| 2 | 1,28× | 1,86× | 2 207 Mo | 2 135 Mo |
| 3 | 0,85× | 1,25× | 3 311 Mo | 3 202 Mo |
| 4 | — | 0,93× | — | 4 261 Mo |

Sur le processeur seul, le nôtre tient 3 spectateurs en temps réel, contre 2 pour winget. Avec la carte, il en tient 7 de plus, là où winget n'a aucune carte.

**Les fils.** La chaîne processeur avec d'autres réglages, une conversion puis trois ensemble :

| réglage | n = 1 | n = 3, chacune |
|---|---|---|
| `-threads 4 -filter_threads 2` | 3,57× | 1,25× |
| `-threads 6 -filter_threads 2` (le serveur) | 3,73× | 1,25× |
| `-threads 8 -filter_threads 2` | 3,56× | 1,25× |
| `-threads 12 -filter_threads 2` | 3,68× | 1,24× |
| `-threads 6 -filter_threads 1` | 2,92× | 1,24× |
| `-threads 6 -filter_threads 4` | 3,57× | 1,23× |

Les réglages du serveur (choisis sous Linux) sont déjà les bons sous Windows. Seul `-filter_threads 1` perd, et seulement quand la conversion est seule.

### L'iGPU Vega par AMF

La chaîne entière marche sur l'iGPU : `-hwaccel amf -hwaccel_output_format amf`, puis `vpp_amf` pour réduire, puis `h264_amf`.

- **Piège :** sur une source sans étiquette de couleurs, `vpp_amf` doit recevoir `color_profile=bt601`, sinon les couleurs sortent fausses (VMAF 59). Le réglage semble inversé.
- **Vitesse :** extrait SDR 4K HEVC vers 1080p à 8 Mb/s, qualité `balanced`. 5,36× seule, 2,98× à deux, 1,99× à trois, soit 6× le temps réel en tout. Mémoire : 575 Mo par conversion.
- **Qualité (VMAF)**, même extrait vers 1080p à 8 Mb/s, contre la source réduite par zscale Lanczos :

| Encodeur | VMAF |
|---|---|
| x264 veryfast | 95,95 |
| NVENC p4 (GTX 1080) | 97,35 |
| AMF `quality` | 95,04 |
| AMF `balanced` | 95,01 |
| AMF `speed` | 94,94 |

  Le VMAF a été calculé avec le FFmpeg de winget, qui a libvmaf.
- **Ce qui manque :**
  - Le serveur n'a pas encore de chaîne AMF.
  - Les tons HDR n'y ont pas de filtre à nous.
  - Le pilote AMD pour Windows n'offre pas le décodage vidéo Vulkan sur Vega.
- **`scale_d3d11`** échoue (texture 80070057), avec winget aussi : c'est un défaut de FFmpeg lui-même.
- **`-hwaccel d3d11va`** prend l'adaptateur 0 (la NVIDIA) par défaut.

### Côté serveur

- **`config` :** `ownFFmpeg` cherche `ffmpeg.exe` sous Windows (`bin/ffmpeg` avant). Sans cela, le serveur ne trouvait pas notre FFmpeg à côté de lui et prenait celui du PATH.
- **`lowerPriority` :** sous Windows, les travaux de fond (aperçus, vignettes, empreintes, repères) passent en `BELOW_NORMAL_PRIORITY_CLASS`, comme le nice 10 de Linux. Avant, ils ne changeaient rien. Le test `TestLowerPriorityOnWindows` le vérifie.
- **Le cache CUDA** (`warmCUDACache`, `seedCUDACache`) marche tel quel sous Windows : `CUDA_CACHE_PATH` suffit, même sans `SystemRoot`.
- **Les tests de `internal/transcoding`, `mediaanalysis`, `livetv` et `platform/config`** avec notre FFmpeg dans le PATH, tour au calme : tous passent (`transcoding/ffmpeg` en 300 s). Pendant les constructions, `TestBurnInStartsAtOnceWithoutSubtitleYet` avait dépassé ses 20 s une fois ; seul et au calme, il passe (4,9 s avec winget).

### Ce qui a été installé sur la tour

- **MSYS2**, par winget (`MSYS2.MSYS2`), dans `C:\msys64`.
- **Paquets MSYS2 :**
  - outils de base : make, diffutils, patch, tar, xz, curl, gnupg, unzip ;
  - UCRT64 : gcc, nasm, pkgconf, cmake, meson, ninja, clang, glslang, zimg, x265, lame, libvorbis, amf-headers ;
  - CLANG64, pour l'essai clang : clang, lld, nasm, pkgconf, cmake, meson, ninja, zimg, x265, libvorbis, amf-headers, glslang.
- **Docker :** les images `debian:12` et `pf-linux-run:trial` (bibliothèques d'exécution pour l'essai Linux).

Rien d'autre : ni pilote, ni réglage du système. Pas de grandes pages : elles demandent le droit « Verrouiller des pages en mémoire » dans la stratégie locale. La résolution du minuteur n'a pas été touchée : FFmpeg n'attend que pour `-readrate`, qui règle la cadence et non la vitesse.

### En bref

- `build-windows.sh` construit notre FFmpeg pour Windows : statique, 52 Mo. Ce sont les mêmes sources que sous Linux, et les mêmes images au bit près (à quelques octets près pour les tons AVX2 et l'AAC `nmr`, sans effet audible ni visible).
- Sur cette tour, avec winget, le serveur n'avait aucune carte (NVENC 13.1 refusé par le pilote 582). Avec le nôtre :
  - 7 conversions HDR10 4K vers 1080p à 1,2× sur la GTX 1080 ;
  - 3 en temps réel sur le processeur seul, contre 2 avec winget ;
  - premier segment en 0,35 à 0,5 s sur la carte, contre 1,9 s avec winget.
- Le correctif 0098 retire 6 s, et jusqu'à 15 s sur une machine chargée, au démarrage CUDA sans cache. Il sert aussi sous Linux.
- Aucune option de compilation ne rapporte plus de 2 % sur les vraies chaînes : gcc `-O3`, comme sous Linux.

## Windows : la GTX 1080 face à la RTX 3050 (2026-12-06)

But : que la GTX 1080 sous Windows serve au moins autant de spectateurs que la RTX 3050 sous Ubuntu, sans attente et sans image moins bonne. La 3050 en sert 12 sur 8 places, 0 s d'attente (« Banc long », plus haut).

### Conditions

- **La tour :** Ryzen 7 5700G, GTX 1080 de 8 Go (Pascal GP104, pilote 582.78), Windows 11. Notre FFmpeg pour Windows (`build-windows.sh`, série jusqu'à 0098). Le serveur lancé tel quel sous Windows, sans Docker.
- **Les films :** les quatre du banc long du portable (Interstellar, Forrest Gump, Heart et L'Odyssée, 4K HEVC 10 bits dont trois HDR10), copiés depuis le portable. Ils sont refaits 3 fois bout à bout sans réencoder, soit 36 à 39 min chacun.
- **Les clients :** `banc_long_windows.py`, le `banc_long.py` du portable. Seule différence : une connexion gardée ouverte par spectateur. Avec `urllib`, une connexion par requête épuisait les ports de Windows (WinError 10013 puis 10054), et le premier essai à 12 n'a pas compté. Comme sur le portable : 1080p H.264, 30 s de tampon, position envoyée toutes les 5 s, 20 min de lecture chacun, un spectateur toutes les 30 s.
- **Les mesures :** `mesures_windows.py`, chaque seconde :
  - la carte par `nvidia-smi dmon` : puissance, mémoire, SM, encodeur, décodeur, horloges, PCIe ;
  - le processeur occupé (GetSystemTimes) ;
  - le processeur pris par FFmpeg et par Defender (compteurs PDH) ;
  - la mémoire, les écritures du disque et la taille du dossier des conversions.
- **Ce qui manque aux mesures :**
  - La puissance du processeur : Windows n'a pas de compteur RAPL sans pilote noyau, et je ne suis pas administrateur.
  - Le processeur du serveur lui-même : le compteur a lu 0, faute de reconnaître les binaires d'essai renommés. Le processeur de FFmpeg, lui, est mesuré.
- **`orchestre_windows.py`** fait chaque essai : il arrête le serveur et FFmpeg, vide le cache des conversions, relance le serveur et attend sa détection des puces, puis lance les clients et les mesures. Avance réglée à 10 min. Avant le correctif 5522f2d6, il lisait la ligne de détection du démarrage d'avant, et le premier spectateur attendait ~8,4 s la vraie détection : p8-8 et p8-12 en gardent la trace.
- **Le reste de la tour :**
  - Defender analyse en temps réel le dossier du banc : 0,4 à 1,8 cœur pendant les essais, soit 390 à 1 050 s de processeur. Le dossier n'est pas exclu, et je ne l'ai pas changé : il faut être administrateur, et c'est un réglage du système.
  - Une autre session faisait tourner des tests Go en conteneur, environ un cœur, sans la carte.
  - Le bureau de Windows prend ~1,46 Go de la carte.
- **Au repos, serveur lancé :** carte 19,3 W à 300 MHz, 1,8 Go de mémoire de carte.

### La chaîne du serveur, et ce qui limite la carte

Le serveur détecte la carte et prend, pour Chrome en 1080p H.264 :
- **le décodage :** `-hwaccel cuda -hwaccel_output_format cuda -threads 1 -frame_queue_size 1` ;
- **le filtre :** `scale_cuda` Lanczos vers p010, puis `tonemap_protoflix_cuda` dynamique pour les films HDR10 (pic 1 242 pour Interstellar, 1 000 pour Forrest, 97 pour L'Odyssée) ; nv12 pour Heart, en SDR ;
- **l'encodeur :** `h264_nvenc`, `-tune hq -rc vbr`, p4 à 5,4 Mb/s (Interstellar) ou 3,5 Mb/s (Forrest), p3 à 12 Mb/s (Heart, L'Odyssée) ;
- **la sortie :** HLS en fMP4, segments de 2 s, le premier d'une seconde.

**Les conversions ensemble, sans `-readrate`** (`parallele_windows.py`, 60 s prises à 5 min de chaque film, les quatre films tour à tour) :

| Conversions | Vitesse totale | La plus lente | Décodeur | Encodeur | SM | Carte |
|---|---|---|---|---|---|---|
| 1 | 8,5 à 8,8× | — | | | | |
| 4 | 11,15× | 2,43× | 97 à 99 % | ~30 % | ~30 % | ~95 W |
| 6 | 11,4× | 1,69× | 97 à 99 % | ~30 % | ~30 % | ~95 W |
| 7 | 11,42× | 1,46× | 97 à 99 % | ~30 % | ~30 % | ~95 W |
| 8 | 10,9 à 11,0× | 1,21 à 1,22× | 97 à 99 % | ~30 % | ~30 % | ~95 W |
| 9 ou 10 | la 9ᵉ échoue | | | | | |

- **Le décodeur NVDEC est le plafond.** Pascal n'en a qu'un, et il est plein dès 4 conversions : ~11× le temps réel en tout sur du 4K HEVC 10 bits, soit ~264 images/s. L'encodeur et les cœurs CUDA restent à 30 %. La 3050 fait ~15×.
- **La carte ne bride pas.** À pleine charge, le décodeur tourne à 1 683 MHz sur 1 708, sans aucune raison de freinage (`clocks_throttle_reasons`). La carte reste en état P2 (mémoire à 4 513 MHz au lieu de 5 005), comme le pilote le fait pour tout calcul : on ne peut pas le changer sans toucher au pilote.
- **La 9ᵉ conversion** échoue : `OpenEncodeSessionEx failed: incompatible client key (21)`. Le pilote d'une GeForce n'ouvre que 8 sessions NVENC.
- **`-resize` de `hevc_cuvid`** (réduire dans NVDEC même, essayé avec une construction de notre FFmpeg avec cuvid) :
  - seul : 9,38× contre 8,79× ;
  - à 8 : 10,67× contre 11,0×, et 860 Mo de carte en plus.

  Pas retenu, donc pas de VMAF.
- **Les préréglages NVENC** n'y peuvent rien : l'encodeur est à 30 %.
- **Avec `-readrate 1.5`** (le serveur, après les 60 premières secondes), chaque conversion va à 1,5× au plus. Sur 8 places, cela donne 12× au plus, au-dessus de ce que le décodeur tient.

### Un défaut de Windows trouvé en route : des 404 en pleine lecture

Au premier essai à 8 places, 2 des 8 spectateurs ont reçu un 404 sur un segment ou une playlist au milieu de la lecture.

- **La cause :** sous Windows, FFmpeg et le serveur remplacent les playlists par renommage (`MoveFileExW`). Or :
  - le renommage échoue si quelqu'un a le fichier ouvert sans `FILE_SHARE_DELETE` (`os.Open` de Go ne l'a pas) ;
  - l'ouverture échoue (`ACCESS_DENIED`) pendant le remplacement.
- **Reproduit en Go :** une playlist remplacée chaque milliseconde et lue par quatre goroutines. En 10 s, 87 % des renommages et 1 439 ouvertures sur 80 145 échouent.
- **Correctif** (3747b0b3, `internal/platform/sharedfile`) :
  - ouvrir en partageant aussi la suppression ;
  - réessayer 100 ms au plus une ouverture refusée pendant un remplacement ;
  - renommer avec la sémantique POSIX (`FileRenameInfoEx`, Windows 10 1809 et après).

  Le même essai : 0 échec. Les lectures HLS, la fédération, `keepup` et `release` passent par là ; sous Linux, rien ne change.
- **Reste côté FFmpeg :** son `win32_rename` (`-hls_flags temp_file`) gagnerait la même sémantique POSIX. Proposé en correctif à part, pas encore fait.

Tous les essais ci-dessous ont été refaits avec ce correctif.

### Le banc long

| Essai | Places | Plafond de lectures | Spectateurs | Servis | Attente | Carte, moy. | Carte, énergie | Décodeur moy. | Carte au plus | FFmpeg au plus | Disque écrit (serveur + FFmpeg) | Dossier au plus |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Serveur d'avant | 6 | 9 | 12 | **9 / 12** (3 refus 503) | 0 s | 93,4 W | 134,6 kJ | 86,6 % | 4 386 Mo | 6 | 13,8 Go | 11,7 Go |
| 8 places | 8 | 12 | 8 | 8 / 8 | 0 s ¹ | 94,7 W | 133,7 kJ | 88,1 % | 5 086 Mo | 8 | 14,3 Go | 12,2 Go |
| 8 places | 8 | 12 | 12 | 12 / 12 | **1 290 s en tout, 382 s au plus** | 90,9 W | 168,6 kJ | 80,2 % ² | 4 939 Mo | 9 | 16,3 Go | 13,2 Go |
| 8 places, `-readrate 3` | 8 | 12 | 12 | 12 / 12 | ~970 s en tout, 241 s au plus | 96,5 W | 165,3 kJ | 91,0 % | 5 119 Mo | 12 | 17,8 Go | 13,6 Go |
| 7 places | 7 | 11 | 11 | 11 / 11 | 21,8 s en tout (10,6, 8,9 et 2,3 s) | 97,1 W | 145,8 kJ | 89,8 % | 5 420 Mo | 7 | 15,0 Go | 12,1 Go |
| **8 places, 11 lectures** | 8 | **11** | 11 | **11 / 11** | **3 s en tout, 2,0 s au plus** | 93,5 W | 140,3 kJ | 89,7 % | 5 113 Mo | 8 | 14,2 Go | 12,0 Go |
| Serveur modifié, raccords gardés | 8 | 11 | 11 | **11 / 11** | **1 s en tout** ³ | 93,9 W | 141,0 kJ | 90,4 % | 5 502 Mo | 8 | 15,2 Go | 12,4 Go |
| Serveur modifié, pauses, sauts, arrêt | 8 | 11 | 12 | **11 / 12** (le 12ᵉ refusé, 503) | 4 s en tout, 1 s au plus | 84,1 W ⁴ | 151,5 kJ | 80,4 % | 4 986 Mo | 8 | 16,4 Go | 10,1 Go |

¹ Le spectateur 8 a attendu 1,0 s juste après son départ. Le premier a attendu 8,4 s, à cause de l'orchestre (voir les conditions).
² Le décodeur reste à 100 % de la 4ᵉ à la 22ᵉ minute ; la moyenne compte la fin, plus calme.
³ Les tests Go d'une autre session ont lancé FFmpeg sur la tour de 13 h 26 à 13 h 30, pendant cet essai.
⁴ 30 min avec les pauses. Un premier passage, troublé par ces mêmes tests de 13 h 04 à 13 h 06, a été refait ; il donnait la même chose.

**Les raccords** (essai à 11 avec raccords gardés, le premier spectateur, Interstellar, avec une pause de 200 s à 60 s, garde tous ses segments) : `verif_raccords.py`, avec notre FFmpeg pour Windows, décode chaque partie.
- 4 parties, segments 0 à 618 sans trou de numéro ;
- aucune erreur de décodage, aucun écart de plus de 100 ms entre deux images ;
- aux raccords 2 et 3, la première image suit la dernière d'exactement une image (0,042 s) ;
- au premier, l'écart est nul. C'est le même défaut que sous Linux (plus haut) : la première partie démarre à +0,125 s.

Windows ne change donc rien aux raccords.

**Pauses, sauts et arrêt** (serveur modifié, 12 arrivées, mêmes comportements que sur la 3050) :
- le 12ᵉ est refusé (503), comme voulu : 11 lectures sont déjà sur la carte. La 3050 en sert 12 ;
- pauses de 4 et 7 min : 0 s d'attente ;
- saut de 15 min en avant (Heart) : 2,17 s ;
- les deux sauts du spectateur 10 : 2,44 et 0,96 s ;
- arrêt à 5 min : propre ;
- **saut de 6 min en arrière sur L'Odyssée : 8,79 s** (9,22 s au premier passage), contre 2,23 s sur la 3050. Le spectateur garde sa place : aucune place rendue ni prêtée au journal pendant ces 8,8 s. C'est le démarrage même de la conversion qui est lent. **L'explication :** L'Odyssée n'a qu'une image clé toutes les 10,18 s (Interstellar : toutes les 1,3 à 10 s). FFmpeg décode donc jusqu'à 10 s de 4K avant la première image demandée, et à décodeur plein chaque conversion n'en a que ~1,4× : ~7 s, plus le premier segment. **Pour un vrai spectateur, ce saut ne coûte rien :** il recule dans ce qui est déjà converti, et le lecteur web (`serverPlayback.ts`) y va seul, sans demander au serveur de repartir (`Seek` : « à une position hors de ce qui est produit »). Seul le client du banc redemande toujours. Avec l'hybride (plus bas), le décodeur moins plein, le même saut prend 6,89 s.

- **À 12 sur 8 places**, le décodeur ne suit plus. Les conversions prêtées doivent rattraper leur lecteur, et 24 fois le journal dit qu'une lecture « ne trouve pas de place ». Les spectateurs de L'Odyssée, plus légère, n'attendent presque pas ; ceux des trois films 4K HDR10, jusqu'à 382 s.
- **`-readrate 3`** laisse les conversions prendre plus d'avance quand la carte a du jeu. Cela aide un peu (241 s au plus au lieu de 382), mais pas assez : pas retenu.
- **À 7 places et 11 lectures**, 68 prêts et 10 « pas de place ». Trois attentes, de 10,6, 8,9 et 2,3 s.
- **À 8 places et 11 lectures**, 50 places rendues et 48 reprises. 3 s d'attente en tout : 2 s pour le spectateur 8 (L'Odyssée), 1 s pour le 9. Premiers segments en 0,39 à 1,36 s. Garder 8 places laisse le décodeur partagé entre plus de conversions, et une conversion qui reprend trouve une place sans attendre qu'une autre en rende une.
- **Le disque :** Windows écrit 27 à 54 Go pendant un essai, dont 14 à 18 Go par le serveur et FFmpeg ; le reste vient du système et des autres programmes. Le dossier des conversions monte à 12-13,6 Go.

### Ce qui change dans le serveur (1191ab79)

- **8 places sur Pascal et après** (`nvidiaEncodesFor`), au lieu de 6 : la 1080 en tient 8 à 1,21× ou plus. 8, c'est aussi le nombre de sessions NVENC qu'ouvre une GeForce.
- **`Hardware.MaxPlaybacks` :** les lectures sur la carte, en cours ou arrêtées en avance, sont bornées sous 1,5 fois les places quand le décodeur, et non les places, est la limite. Sur Pascal (`compute_cap` 6.x), 11. Les cartes plus récentes gardent 1,5 fois leurs places, soit 12 sur la 3050. Tests : `TestMaxPlaybacks`, `TestNvidiaPlaybacksFor`.
- **L'hybride sur Nvidia** (`hybridCard`, `hybridDecoderArgs`) : le processeur décode (`-init_hw_device cuda=cu -filter_hw_device cu -threads 6`), puis `format=p010le|nv12,hwupload` passe l'image à la carte. Le reste de la chaîne CUDA ne change pas. `nvidiaHybridMax` ne dépasse jamais les 8 sessions NVENC, places comprises. Il est éteint par défaut ; on l'allume avec `PROTOFLIX_TRANSCODE_HYBRID=true` ou le réglage. Test : `TestHybridNvidia`. Mesuré plus bas, hors du serveur : avec 8 places, le serveur ne le lance pas encore.

### L'hybride sur la 1080 : le processeur décode une partie des films

Mesuré avec `parallele_windows.py` (`PF_HYBRID`, `PF_HYBRID_THREADS`), comme plus haut : 8 conversions sans `-readrate`, 60 s prises à 5 min de chaque film, les quatre films tour à tour. Les dernières sont décodées par le processeur (`-init_hw_device cuda=cu -filter_hw_device cu -threads N`, puis `format=…,hwupload`, la même chaîne CUDA). L'occupation du processeur n'a pas été relevée dans ces essais. Tour au calme.

| Sur la carte + hybrides | Fils de décodage | Vitesse totale | La plus lente | Les hybrides | Décodeur | Encodeur | Carte |
|---|---|---|---|---|---|---|---|
| 1 hybride seul | 6 | 2,83× | — | Interstellar 2,83× | 0 % | 11,5 % | 52 W |
| 8 + 0 | — | 10,86× | 1,21× | — | 97,8 % | 29,3 % | 92,6 W |
| 6 + 2 | 4 | 13,53× | 1,15× | Heart 1,55×, L'Odyssée 1,15× | 68,8 % | 29,1 % | 86,7 W |
| 6 + 2 | 6 | 13,59× | 1,29× | Heart 1,62×, L'Odyssée 1,29× | 77,2 % | 33,3 % | 92,1 W |
| **6 + 2** | **8** | **13,94×** | **1,35×** | Heart 1,75×, L'Odyssée 1,35× | 79,7 % | 33,5 % | 96,5 W |
| 5 + 3 | 6 | 14,07× | 1,04× | Forrest 1,49×, Heart 1,27×, L'Odyssée 1,04× | 52,6 % | 26,2 % | 81,2 W |
| 4 + 4 | 6 | 13,29× | 0,76× | 0,76 à 1,01× | 32,8 % | 19,6 % | 69,1 W |

- **Deux films décodés par le processeur font gagner 28 %** : 13,9× au lieu de 10,9×, et la plus lente va plus vite (1,35× au lieu de 1,21×). Les six restés sur la carte passent de ~1,4× à ~1,8×, car le décodeur n'est plus plein.
- **À trois, le processeur devient la limite** : la plus lente tombe à 1,04×, sous le 1,2× qu'il faut pour suivre. À quatre, sous le temps réel.
- **Les fils :** 8 vaut un peu mieux que 6, et 4 moins bien.
- **13,9×, c'est assez pour 12 spectateurs** (12× avec `-readrate 1.5` sur 8 places), avec un peu de marge.
- **Les images sont les mêmes au bit près** : 5 s d'Interstellar (HDR10, tons de la carte) et de Heart (SDR), décodées par la carte ou par le processeur, puis passées par la même chaîne CUDA, donnent les mêmes `framemd5` image par image.

### L'hybride dans les places de la carte (58a9d83d), et le banc long à 12

Avant, le serveur ne lançait l'hybride qu'en plus des places de la carte. Sur la 1080, les 8 sessions NVENC sont déjà toutes prises, donc il ne le lançait jamais. Maintenant, avec **`Hardware.DecodePlaces`**, l'hybride allumé :
- **Les places :** une carte dont les places sont toutes ses sessions d'encodage, et dont le décodeur est la limite, en décode au plus `DecodePlaces`. Les autres places sont décodées par le processeur. Sur Pascal avec 8 places, 6 et 2 (`nvidiaDecodePlacesFor`). Aucune conversion hybride ne s'ajoute au-delà des 8.
- **Rendre et reprendre :** les conversions hybrides rendent leur place loin en avance, la prêtent (la plus légère d'abord) et la reprennent comme les autres. À chaque reprise, le serveur choisit où décoder selon la place libre à ce moment. Un saut dans une conversion en cours garde son décodage.
- **Les lectures :** 1,5 fois les places, soit 12, au lieu des 11 de `MaxPlaybacks`.
- **Hybride éteint :** rien ne change, 8 places décodées par la carte et 11 lectures.
- **Tests :** `TestPooledPlaces`, `TestPooledHybridReleasedAndBack`, `TestPooledPlaybacks`, `TestNvidiaDecodePlacesFor`.

**Le banc long avec l'hybride allumé** (`PROTOFLIX_TRANSCODE_HYBRID=true`, mêmes conditions que plus haut). Pendant l'essai, `ffmpeg.exe` comptait 6 conversions décodées par la carte et 2 par le processeur, comme prévu.

| Essai | Servis | Attente | Premier segment | Carte, moy. | Carte, énergie | Décodeur moy. | Processeur occupé, moy. | FFmpeg, processeur | Carte au plus | Disque écrit (serveur + FFmpeg) | Dossier au plus |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 12 spectateurs | **12 / 12** | **1,1 s en tout** (1,0 et 0,1 s) | 0,49 à 2,37 s | 99,2 W | 152,0 kJ | 83,6 % | 91 % ¹ | 9 458 s, 6,2 fils en moyenne | 4 606 Mo | 17,6 Go | 14,4 Go |
| 12, pauses, sauts, arrêt | **12 / 12** | **1,2 s en tout** (1,1 et 0,1 s) | 0,49 à 2,42 s | 89,2 W ² | 160,7 kJ | 74,1 % | 83 % ¹ | 12 421 s | 4 557 Mo | 19,1 Go | 12,3 Go |

¹ Les 16 fils du 5700G. FFmpeg en prend ~6 à 7, Defender ~0,6. Le reste n'est pas attribué : d'autres sessions travaillaient sur la tour pendant ces essais. La puissance du processeur n'est pas mesurable ici (voir les conditions).
² 30 min avec les pauses.

- **À 12 :** 45 places prêtées et 41 reprises sur place prêtée, plus 4 reprises sur place libre. Aucune lecture n'a « trouvé de place » trop tard : aucun avertissement au journal. 1 à 9 parties par lecture.
- **Avec les comportements :** 23 places prêtées, 18 reprises sur place prêtée et 3 sur place libre.
  - pauses de 4 et 7 min : 0 s d'attente ;
  - saut de 15 min en avant (Heart) : 1,71 s ;
  - les deux sauts du spectateur 10 : 2,73 et 4,41 s ;
  - saut de 6 min en arrière sur L'Odyssée : 6,89 s (8,79 s sans l'hybride ; voir plus haut pourquoi ce saut ne coûte rien à un vrai spectateur) ;
  - arrêt à 5 min : propre.
- **Le premier segment** monte à 2,4 s au plus, contre 1,4 s sans l'hybride. Un démarrage décodé par le processeur ouvre le décodeur logiciel et envoie l'image à la carte.
- **Le bus PCIe** reçoit 1,4 Go/s en moyenne, contre 40 Mo/s sans l'hybride : ce sont les images 4K décodées envoyées à la carte. Au plus 6,2 Go/s, loin de ce que tient le PCIe 3.0 x16.
- **Le processeur** est très pris : la tour reste utilisable pour un usage léger, mais pas pour un autre travail lourd en même temps.


### Côte à côte

| | RTX 3050 4 Go, Ubuntu | GTX 1080 8 Go, Windows |
|---|---|---|
| Décodeur, 4K HEVC 10 bits | ~15× | ~11× (un seul NVDEC, plein) |
| Places | 8 | 8 |
| Lectures au plus | 12 | 11 ; 12 avec l'hybride |
| Servis | 12 / 12, 0 s d'attente | 11 / 11, 1 à 3 s d'attente en tout ; **avec l'hybride, 12 / 12, 1,1 s en tout** |
| Avec pauses, sauts, arrêt | 12 / 12, 0 s | 11 / 12 ; avec l'hybride, 12 / 12, 1,2 s en tout |
| Saut en arrière sur L'Odyssée, plein | 2,23 s | 8,79 s ; 6,89 s avec l'hybride |
| Premier segment | 0,33 à 0,59 s (après la détection) | 0,39 à 1,36 s ; 0,49 à 2,42 s avec l'hybride |
| Carte, moyenne | 55,8 W | 93,5 W ; 99,2 W avec l'hybride |
| Carte, énergie pour 20 min | 85,6 kJ (12) | 140,3 kJ (11) ; 152,0 kJ (12, hybride) |
| Carte au plus | 3 245 Mo | 5 113 Mo (dont ~1,46 Go au bureau) |
| Processeur | 13,9 W, 10 % | non mesuré en W ; FFmpeg 662 s de processeur, Defender 394 s ; avec l'hybride, FFmpeg 9 458 s (~6 fils sur 16) |

**La 1080 sous Windows sert donc autant de spectateurs que la 3050 sous Ubuntu, 12, avec l'hybride allumé.** Elle le fait au prix du processeur (~6 fils du 5700G) et de presque deux fois l'énergie de carte. Sans l'hybride, elle en sert 11.

**Pour aller au-delà :** l'iGPU Vega par AMF, qui décode et encode seul (6× en tout sur du 4K SDR, plus haut), soit environ 4 spectateurs de plus en théorie. Il faut d'abord une chaîne AMF dans le serveur et des tons HDR pour elle, puis mesurer la 1080, l'hybride et la Vega ensemble : ils partagent le processeur et la mémoire.

### L'iGPU Vega sous Windows : pas de vidéo Vulkan, DirectX et AMF marchent (2026-12-06)

- **Pilote AMD mis à jour** (accord de l'utilisateur) : de 31.0.12002.92 (juin 2022) à Adrenalin 26.12.1, branche Polaris/Vega (31.0.21927.6001, novembre 2026), le dernier pour les iGPU Vega. Vulkan passe de 1.3.212 à 1.3.260.
- **Aucune extension vidéo Vulkan sur la Vega, avant comme après** (`vulkaninfo`, 148 extensions, aucune `VK_KHR_video_*`). La chaîne Vulkan de bout en bout du portable sous Linux (RADV) n'existe donc pas sous Windows. La 1080, elle, propose décodage et encodage vidéo Vulkan, sur le même NVDEC et les mêmes sessions NVENC.
- **DirectX 11, notre FFmpeg pour Windows (`C:\pfbench\bin`), Interstellar 4K HDR10, 10 s, décodage seul vers `null`, une passe :** adaptateur 0 (1080) 1,09 s (9,2×) ; adaptateur 1 (Vega) 1,95 s (**5,1×**), 0,25 s de processeur.
- **AMF sur la Vega** depuis ces images : `hwdownload`, réduction en 1080p sur le processeur, `h264_amf` à 8 Mb/s, 10 s en 3,26 s (3,1×), 8,6 s de processeur. Sans tons ; une passe, pour voir que la chaîne marche. `scale_d3d11=1920:1080:format=nv12` depuis du P010 échoue (« Error reinitializing filters »), à reprendre avec la chaîne DirectX.

### Ce qui a été installé

Rien sur le système. Seulement une variante de notre FFmpeg avec cuvid (pour `-resize`), construite dans `C:\pfbench` et effacée à la fin avec les films et les caches.

### XviD en AVI : remuxé pour Media3, et les temps des B-frames rétablis (2026-12-08)

Le propriétaire voyait le son décalé de l'image sur la TV (Realtek RTD2851A, `OMX.realtek.video.decoder`), en lecture directe de `Lost.S03E02…XviD.avi`. Le fichier lui-même est synchrone : vidéo 2431,92 s, audio 2431,97 s.

Ce qu'est ce fichier (lu dans son `idx1`, sans le lire sur le serveur) :
- MEncoder, XviD 608×336 à 25 i/s ;
- **pas** de B-frames empaquetées : aucun paquet ne contient deux VOP, contrairement à ce qu'on pensait. Il y a 780 I, 22 943 P et 37 075 B, en ordre de décodage (I P B B P…) ;
- MP3 à 48 kHz et 128 kb/s, une trame de 384 o par bloc (en-tête `scale 1152 / rate 48000`, 101 332 blocs).

Ce que fait Media3 1.11.1 (`ChunkReader`, décompilé) : chaque bloc reçoit le temps `durée × rang / nombre de blocs`, donc dans l'ordre de **décodage**. Les B-frames sortent ainsi avec les temps de leurs voisines. Sur la TV, pendant une lecture directe de ce type, `VideoRenderQualityTracker` a signalé en continu des images « plus tôt qu'attendu ». Le décodeur Realtek a aussi échoué (`0x80001009`) sur S03E03, un fichier de la même série. Côté extracteur, l'erreur ne vaut qu'une à deux images (40 à 80 ms). Ce qui s'y ajoute vient du décodeur et du rendu de la TV, qui reçoivent ces temps faux. Cette part n'a pas été mesurée à la caméra : la TV était occupée.

Mesuré sur un fichier de test (pas Lost), avec le FFmpeg 9.0.2 de Windows :
- fichier : éclair et bip toutes les 2 s, `mpeg4 -vtag XVID -bf 2`, MP3 128 kb/s à 48 kHz, en-tête audio réécrit comme celui de MEncoder ;
- remux en HLS fMP4 sans `+genpts` : pts = dts pour chaque image, donc l'ordre de décodage, comme dans Media3 ;
- avec `-fflags +genpts` : pts rétablis (0,12 / 0,04 / 0,08…) ;
- après un saut à 60 s (`-noaccurate_seek -ss 60`), bip moins éclair : −1 à −17 ms. C'est moins d'une trame MP3 (24 ms), donc synchrone.

Ce qui change :
- pour `androidtv@1` et `android-mobile@1`, le MPEG-4 Part 2 n'est plus lu en direct depuis un AVI. Il est remuxé en HLS fMP4, image et son copiés ;
- une vidéo MPEG-4 copiée reçoit `-fflags +genpts` en entrée et `-bsf:v mpeg4_unpack_bframes` en sortie. Ce filtre ne change rien à un flux non empaqueté, et rend valide en MP4 un DivX empaqueté.

Sur le téléphone (2026-12-10) :
- **Montage :** Pixel 9 Pro (Android 17), app mobile de débogage, ADB en Wi-Fi. Serveur jetable dans un conteneur (`--cpus 2 --memory 1g`), avec `adb reverse`, compte de test. Même fichier de test (éclair et bip toutes les 2 s). Son et image enregistrés par scrcpy 5.0.1 (`--audio-source=playback`, 60 i/s), puis bip moins éclair mesuré sur l'enregistrement. Ce chiffre inclut le biais propre à scrcpy, qui n'est pas mesuré.
- **Décodeur :** le téléphone choisit `c2.exynos.mpeg4.decoder`, matériel, dans les deux cas. Aucune alerte `VideoRenderQualityTracker` dans un cas comme dans l'autre, contrairement à la TV.
- **Lecture directe de l'AVI (serveur sans le correctif) :** −25 à +36 ms, médiane +24 ms, sur 18 couples hors démarrage.
- **Remux en fMP4 (serveur corrigé) :** +5 à +74 ms, médiane +30 ms, sur 19 couples hors démarrage.
- **Hors mesure :** les 2 ou 3 premiers couples de chaque enregistrement (−130 à −500 ms) tombent pendant la mise en route de la capture, dans les deux cas.
- **Verdict :** le téléphone n'avait pas le gros décalage de la TV, son décodeur Exynos remet les images en ordre lui-même. Le remux le garde synchrone, à quelques millisecondes près de la lecture directe, avec un écart plus dispersé. La cause de cette dispersion n'est pas établie.

Sur la TV, le remux saccade (2026-12-10, corrigé par dfcc0890) :
- **Constat :** `Lost.S03E15…XviD.avi` (MPEG-4 ASP 624×352, B-frames, MP3) passait à environ 8 images/s sur la TV de référence, remuxé en fMP4. Le Pixel était au repos (charge 0,3).
- **Cause, lue dans le logcat de la TV :** `OMX_VDEC: ooo: … diff=-80000` puis `frame dropped`, deux images sur trois (803 en quelques minutes). Avec les vrais temps, les B-frames arrivent dans l'ordre de décodage, donc avec des temps qui reculent. Le décodeur Realtek les tient pour en retard et les jette. Les temps du remux sont justes : même sortie avec le FFmpeg de `/opt/protoflix-test` et celui du paquet.
- **Correctif :** pour `androidtv@1`, le MPEG-4 Part 2 n'est admis qu'en Simple Profile, sans B-frames. Un XviD ou un DivX est converti ; le téléphone garde le remux. Sur le Pixel 6 (1.2.0-dev.173), l'épisode part en `hevc_v4l2m2m` 624×352 à 1,05 Mb/s, niveau 3.1. La TV n'a plus jeté aucune image, et le propriétaire l'a vu fluide.
- **Au passage :** quand le serveur redémarre, la TV reprend l'épisode toute seule avec le son mais une image figée. Il faut quitter l'épisode et le relancer.

## Le banc rapide des modes d'énergie (ADR 0062, 2026-12-06)

But : que le serveur mesure lui-même, en quelques minutes et sans film, combien de conversions chaque chaîne tient, pour que `Estimate` et les préréglages (éco, équilibré, max) partent de chiffres et non de suppositions. Puis vérifier ces chiffres face aux bancs longs déjà faits (plus haut).

### Ce que fait le banc

- **Les échantillons sont faits par la machine :** un motif `testsrc2` encodé par la machine elle-même, 48 images puis recopiées sans réencoder jusqu'à 60 s :
  - « 4K HDR10 HEVC » : 3840×2160, 10 bits, 40 Mb/s, métadonnées HDR10 ;
  - « 1080p H.264 » : 20 Mb/s.
  
  L'encodeur est le premier qui marche : NVENC, puis VA-API, puis libx265/libx264. Le filtre `noise` a été retiré du motif, car notre FFmpeg ne l'a pas (`FF_FILTERS`).
- **Les conversions sont celles du serveur.** Le plan de `playback.Decide` est celui de Chrome en 1080p : 6 Mb/s au plus depuis la source 1080p, et les tons HDR vers 1 000 nits pour la 4K. Elles passent par `Engine.Start`, donc avec `-readrate 1.5` et la première minute d'avance.
- **La recherche, chaîne par chaîne :** le nombre de conversions ensemble qui gardent toutes ≥ 1,2× le temps réel. Il y a au plus 5 essais, et le suivant est deviné par la vitesse totale divisée par 1,2. Pour chaque chaîne, le banc garde aussi :
  - ce qui la borne (décodeur, sessions NVENC, processeur, mémoire) ;
  - le nombre d'hybrides en plus (décodage sur le processeur) ;
  - la part de processeur prise ;
  - les watts au repos et au travail : `nvidia-smi`, RAPL, hwmon d'AMD.
- **Aucun spectateur gêné :** une lecture qui démarre arrête l'essai en cours, et le banc le refait 2 min après la dernière lecture.
- **Empreinte**, pour savoir quand refaire le banc : les chaînes et leurs pilotes, la version de notre FFmpeg, le modèle et le nombre de cœurs du processeur.
- **Validation contre des films :** `quickbench_test.go`, mode film (`BANC_RAPIDE_FILM4K`, `BANC_RAPIDE_FILM1080`). Il fait le même banc avec un extrait de vrai film recopié sans réencoder, mesuré sur une fenêtre de 20 s au lieu de 3 s.

### Les trois machines

Chaque fois, le motif d'abord, puis les films aussitôt après, rien d'autre de lourd sur la machine.

**Le portable** (Ryzen 5 5600H ×12, RTX 3050 portable pilote 620.73.04, Vega par VA-API, Ubuntu live noyau 7.0.0-44). FFmpeg de développement `ffmpeg-93/ffmpeg_g` : sans libx265, sans Vulkan, et sans `tonemap_protoflix_cuda` détecté. Films : Interstellar 4K HDR10 (la version longue, depuis 0 s, 120 s) et « Les Parfaits » 1080p H.264 à 7,2 Mb/s.

| Chaîne | 4K motif | 4K film | 1080p motif | 1080p film | Borne | Watts repos → travail (motif / film) | Part du processeur (motif / film) |
|---|---|---|---|---|---|---|---|
| RTX 3050 | 8 (1,56×) | 8 (1,76×) | 8 (2,13×) | 8 (2,14×) | 8 sessions NVENC | 17,6 → 58,7 / 15,6 → 59,8 | 0,75 / 0,93 |
| Vega | **1** (2,73×) | **2** (1,98×) | **6** (1,22×) | **8** (1,27×) | décodeur | 6 → 28,2 / 12,8 → 38 | 0,16 / 0,32 |
| Processeur | 2 (1,51×) | 2 (1,35×) | 3 (2,83×) | 3 (1,48×) | processeur | RAPL 2,6 → 49,9 / 3,2 → 48,6 | 0,96 / 0,98 |

- **Durée :** 86 s avec le motif, 218 s avec les films. Il faut y ajouter 45,2 s de détection : son délai est atteint, car les tons CUDA ne sont pas détectés et Vulkan manque à cette construction, donc les tons de la Vega passent par le processeur.
- **Estimations, motif / films :**

  | Mode | 4K | 1080p | Watts au travail (motif / films) |
  |---|---|---|---|
  | éco | 1 / 3 | 7 / 10 | 28,2 / 38 |
  | équilibré | 12 / 12 | 12 / 12 | 58,7 / 59,8 |
  | max | 15 / 17 | 22 / 25 | 136,8 / 146,4 |
- **Face au banc long :**
  - La RTX y servait 12 spectateurs sur 8 places, avec rendu des places : c'est l'estimation équilibrée des deux bancs.
  - Le processeur y tenait Interstellar à 2 (1,32×) : 2 ici.
  - La Vega y tenait Interstellar à 4, mais à 1,01×, donc moins de 1,2×. Le banc rapide en donne 1 ou 2. Le 1 du motif, avec une vitesse seule de 2,73×, n'est pas expliqué. Les tons sur le processeur (pas de Vulkan) sont la piste ; il faut refaire ce banc avec une construction qui a Vulkan.

**Le N100** (machine du collègue, Intel N100 ×4, iGPU par VA-API, i915, noyau 7.0.0-44). Notre FFmpeg `ff-head` (9.1-protoflix du 2026-11-30, pilote VA `protoflix`). Films : les extraits de 2 min de `banc-films`, Interstellar 4K HDR10 à 5,4 Mb/s et « Les Parfaits » 1080p à 7,2 Mb/s, depuis 0 s. Aucun autre banc ne tournait (charge 0,01 avant).

| Chaîne | 4K motif | 4K film | 1080p motif | 1080p film | Borne | Part du processeur (motif / film) |
|---|---|---|---|---|---|---|
| iGPU | **3** (1,46×) | **4** (1,44×) | **5** (1,33×) | **6** (1,38×) | décodeur | 0,16 / 0,20 |
| Processeur | 1 (1,68×) | 1 (1,65×) | 1 (3,02×) | 1 (1,52×) | processeur | 0,93 / 0,93 |

- **Durée :** détection 1,2 s ; banc 64 s avec le motif, 198 s avec les films.
- **Watts :** non lus. RAPL n'est lisible que par root, et le compte du banc ne l'est pas.
- **Estimations, motif / films :** équilibré 4 / 5 en 4K et 6 / 8 en 1080p ; max 5 / 6 et 7 / 9.
- **Face au banc long :** Interstellar y tenait 5 à 1,12×, et le serveur en garde 5 avec rendu des places. L'estimation équilibrée avec les films donne 5, et 4 avec le motif.
- **Depuis 5ecbd73d,** une carte à moteur partagé ne rend plus ses places (prêt du N100, plus haut). L'estimation ne compte donc plus de places rendues sur l'iGPU du N100, hybrides comprises.

  | Mode | 4K (motif / films) | 1080p (motif / films) |
  |---|---|---|
  | équilibré | 3 / 4 | 5 / 6 |
  | max (avec le processeur) | 4 / 5 | 6 / 7 |

**La tour** (Ryzen 7 5700G ×16, GTX 1080 pilote 582.78, Windows 11). Notre FFmpeg pour Windows (`C:\pfbench\bin`). Film : Interstellar 4K HDR10, la copie de 40 min, à ~4,9 Mb/s, depuis 600 s pendant 240 s. Pas de film 1080p sur la tour, donc pas de 1080p en mode film. La Vega n'est pas une chaîne du serveur sous Windows tant qu'AMF n'y est pas. Aucun FFmpeg d'une autre session ne tournait.

| Chaîne | 4K motif | 4K film | 1080p motif | Borne (motif / film) | Watts repos → travail (motif / film) | Part du processeur (motif / film) |
|---|---|---|---|---|---|---|
| GTX 1080 | **5** + 2 hybrides (1,38×) | **8** (1,22×) | 8 (2,64×) | décodeur et sessions / sessions | 60,2 → 98 / 38,8 → 99,1 | 0,64 / 0,42 |
| Processeur | 2 (1,56×) | 2 (1,36×) | 4 (1,95×) | processeur | non lus (pas de RAPL sous Windows) | 1 / 1 |

- **Durée :** détection 12 s ; banc 93 s avec le motif, 108 s avec le film.
- **Estimations, motif / film :** équilibré 6 / 9 en 4K ; max 11 / 11.
- **Face au banc long :**
  - Sans `-readrate`, 8 conversions y allaient à 1,21 à 1,22× : le film donne 8 à 1,22×.
  - Avec rendu des places, 11 spectateurs sur 11 : c'est l'estimation max des deux bancs.
- **Watts « au repos » trop hauts sur la 1080 :** 60,2 et 38,8 W, contre 19,3 W serveur lancé au repos (section du 2026-12-06, plus haut). La lecture suit de trop près la détection, et la carte n'est pas encore redescendue à 300 MHz. Sur la RTX du portable, l'écart ne se voit pas.

### Ce qu'il faut en retenir

- **Les sessions NVENC et le processeur sont mesurés pareil avec le motif et avec les films.** Sur la RTX, le nombre ne bouge pas, et sur le processeur non plus, à une place près au plus.
- **Sur les chaînes bornées par le décodeur, le motif compte 1 à 3 places de moins que les films** : Vega, iGPU du N100, 1080 en 4K. Le motif est à 40 Mb/s en 4K et 20 Mb/s en 1080p, comme un remux de Blu-ray. Les films de nos bancs sont des copies réencodées à 5 à 7 Mb/s, et le coût du décodage HEVC suit le débit.
- **Pas de facteur de correction.** Le motif est prudent pour une bibliothèque de remux, et juste pour elle. Corriger vers nos copies compressées promettrait des places qu'un remux ne tiendrait pas, et la qualité ne se troque pas.
- **Le banc borne le mode personnalisé.** Pour chaque chaîne, il garde `MaxPlaces` : le plus de conversions qu'elle a tenues ensemble à 1,2× ou plus, quelle que soit la source, hybrides comprises, et jamais plus de 8 sur une carte Nvidia grand public. Ici :

  | Machine | Carte | Processeur |
  |---|---|---|
  | portable (motif) | RTX 8, Vega 6 | 3 |
  | N100 (motif) | iGPU 5 | 1 |
  | tour (motif) | 1080 8 | 4 |

  Les places qu'un administrateur donne à une chaîne (`MaxEncodes`) sont ramenées à ce nombre, et `Estimate` nomme les chaînes réglées au-delà (`over_measured`). Les totaux de la machine, avec ou sans hybride, rendu des places ou processeur, sont l'`Estimate` de chaque réglage.
- **Sa durée :** 64 s sur le N100 (iGPU ~51 s avec les échantillons, processeur 13 s), 86 s sur le portable pour trois chaînes, 93 s sur la tour. Chaque essai attend la première sortie de chaque conversion, puis mesure 3 s ; il y en a jusqu'à 5 par source et par chaîne. Aller plus vite voudrait dire des fenêtres plus courtes, donc des chiffres moins sûrs : je ne l'ai pas fait.
- **Ce qui reste à faire :** un débit d'échantillon tiré de la bibliothèque (la médiane des films 4K) serait plus juste que 40 Mb/s fixes. C'est à décider : le banc deviendrait propre à chaque bibliothèque, et son empreinte aussi.

### Le Pixel 6 (gs101), premier banc sur la machine (2026-12-10)

Mesuré par la session « Architecture création ». Conditions :
- serveur dev-a310fa02 (main du 2026-12-10, arm64), FFmpeg 9.1-protoflix 594131a7 ;
- unité protoflix-test ;
- personne ne regarde : aucune session, aucun ffmpeg ;
- 03:28 CET : le job est parti dès le démarrage, sans attente.

Échantillons du motif fabriqués sur le processeur : le banc n'a pas d'encodeur gs101 pour eux.

| Chaîne | 4K HDR10 | 1080p | Hybrides | Vitesse 4K / 1080p | Part du processeur | Limite |
|---|---|---|---|---|---|---|
| gs101 | 3 | 3 | 0 | 1,34× / 2,88× | 0,17 | décodeur |
| processeur | 1 | 2 | 0 | 1,5× / 1,44× | 0,74 | processeur |

- **Watts :** non lus, aucun compteur sur cette machine.
- **Durée :** 1 min 42 s en tout, dont 1 min 18 s pour gs101 (fabrication des échantillons comprise) et 24 s pour le processeur.
- **Empreinte :** « ffmpeg 9.1-protoflix | cpu arm64 ×8 | gs101 (Google Tensor (gs101)) kernel 7.0.6-1-gs101 ».
- **Aucune alerte :**
  - aucune erreur d'échantillon ;
  - aucune place ramenée ;
  - le mode reste équilibré.
- **La 4K HDR10 est bien convertie** : 3 places, le compte `max_encodes` de la détection.
- **1080p : 3, chacune à 2,88×.** La vitesse laissait de la marge, et le plafond du banc est 6 (deux fois `max_encodes`). Pourtant, le compte s'arrête à 3, sous la limite « décodeur ». Il est probable qu'une 4ᵉ conversion n'a pas pu démarrer, par exemple faute d'instance libre du codec matériel. C'est à lire dans les logs du banc. Ce n'est pas mesuré.

### Le coût de chaque film, mesuré par chaîne (2026-12-10)

Le compte au motif est prudent, mais il est faux pour un film courant : le N100 tient 7 Forrest à 1,1× alors que le banc lui donne 3 places en 4K. Le banc mesure donc aussi ce que coûte chaque conversion à chaque chaîne de cartes, et l'admission somme ces coûts, film par film. Cela généralise le modèle d'`n100.go` à toutes les chaînes. `n100.go` reste en place.

**La mesure.** Pour chaque source de référence, le banc fait trois essais de plus, chacun avec assez de conversions à la fois pour saturer la chaîne. Le temps de la chaîne est alors partagé, et le coût d'une conversion vaut 1 / (vitesse totale) :
- la conversion entière au débit léger ;
- le décodage seul aux deux débits (`StartDecode` : mêmes options de décodeur, images jetées vers `-f null`).

Au débit lourd, la conversion entière vient des essais du compte.

Les deux débits :
- 4K HEVC 10 bits HDR10 : 40 et 12 Mb/s ;
- 1080p H.264 : 20 et 6 Mb/s.

**Le modèle** (`transcoding.CostModel`) :
- **Décodage**, en ms par million de pixels, selon les bits par pixel du film. C'est une droite entre les deux mesures. Sous le débit léger, il ne descend jamais plus bas. Au-delà du débit lourd, il continue sur la même droite. Débit inconnu : le plus lourd.
- **Encodage**, en ms par million de pixels produits : le reste de la conversion une fois le décodage retiré, au débit qui laisse le plus. Il y en a un sans tons HDR et un avec.
- **Somme des deux.** Elle est exacte quand décodeur et encodeur partagent un moteur (iGPU Intel ou AMD). Quand il y a deux moteurs (NVDEC et NVENC), la somme dépasse le plus lent. Aux deux débits mesurés, elle ne donne donc jamais moins que la mesure.
- **Conversions que le modèle ne connaît pas**, comptées comme avant :
  - un autre codec, ou décodé ailleurs que pendant la mesure ;
  - sous-titres incrustés, désentrelacement, HEVC produit ou HDR gardé ;
  - tons Dolby Vision, ou tons faits sur un autre moteur que pendant la mesure.

  Tant qu'une telle conversion tourne, la chaîne ne prend rien de plus par le modèle.

**L'admission :**
- **Plancher.** Une chaîne prend une conversion quand la règle de la détection l'accepte (pièces de `Load`, `MaxEncodes`, coût `n100.go`), comme aujourd'hui. Sinon, elle la prend quand la somme des coûts en cours, plus la nouvelle, tient dans son temps.
- **Vitesse gardée par chaque conversion :** 1,1× sur une chaîne qui ne rend pas ses places, 1,2× quand le rendu est en marche, car chacune doit alors prendre de l'avance pour être arrêtée.
- **Plafond, hors temps moteur.** La limite reste celle d'avant :
  - deux fois le compte de la détection ;
  - 8 sessions NVENC ;
  - la mémoire de la carte et celle du système.
- **`max_places`** n'est jamais sous le compte de la détection. Il compte aussi un film courant par le modèle (4K à 15 Mb/s, 1080p à 8 Mb/s), à 1,1×.
- **`Estimate`** donne une fourchette :
  - `viewers_4k` : un remux lourd (4K à 50 Mb/s, 1080p à 20 Mb/s) ;
  - `viewers_4k_typical` : un film courant.

  La page des modes affiche « n à m lectures 4K HDR à la fois (remux lourd à film courant) ».

**Ce qui fait sa durée :** trois essais de plus par source et par chaîne de carte, soit environ 6 × (première sortie + 3 s), plus deux échantillons de plus à fabriquer.

**Ce que le N100 a montré de bout en bout (2026-12-10, version 273b3734).** Mesuré par la session « Étude complète FFMPEG ». 12 spectateurs arrivent, un toutes les 30 s, et chacun regarde 8 min de Forrest, Interstellar ou Heart :

| Mode | Servis | Refusés (503) | Attente totale | Remarque |
|---|---|---|---|---|
| équilibré | 6 | 6 | 0,2 s | rien rendu ni prêté |
| max (hybride) | 9 | 3 | 268 s | les 9 ont attendu |

- En mode max, le décodage 4K hybride sur les 4 cœurs du N100 ne suit pas. Il prend sans doute aussi du temps aux autres conversions.
- D'où une règle : **le banc mesure aussi les hybrides sur un iGPU**, carte pleine à côté, et une chaîne n'en prend jamais plus qu'il n'en a vu tenir, zéro compris (`ChainBench.HybridMeasured`). Avec une seule carte, `hybridCap` est borné de même. Un banc d'avant, qui ne les a pas mesurés, ne borne rien.
- Avec plusieurs cartes, la lecture n'envoie pas d'hybride à un iGPU : `Estimate` ne les compte pas.
- Ce que donnera le N100 avec ce banc n'est pas encore mesuré.

### N100 : le banc par film, les trois modes et le budget d'éco (2026-12-10, nuit)

**Conditions.** N100 du collègue (Ubuntu 26.04, 4 cœurs, iHD, noyau 7.0), notre FFmpeg 9.1 (`~/v3/ffnew`), service utilisateur `pf-v3` sur 127.0.0.1:8197, données copiées de `~/cmp/pf-data` à neuf pour chaque mode. Branche `claude/modes-energie-banc` : 58a85703 pour équilibré et max, 8c534f40 (budget, verdict de partage) pour éco et le redémarrage. Scripts `~/v3/cost/runmode.sh` et `resume.sh` ; résultats dans `~/v3/notes/` (`multi-cost-*`, `cost-*-policy.json`, `resume.out`). Watts : non lus, le compteur RAPL est réservé à root.

**Le banc (03:18:59, 1 min 56 s ; un banc d'avant le correctif ac433565, 4K seul, prenait 1 min 34 s).**

| Chaîne | 4K | 1080p | Hybrides | Vitesses 4K / 1080p | Processeur | Limite |
|---|---|---|---|---|---|---|
| iGPU (VA-API) | 4 | 6 | 0 (mesuré) | 1,11× / 1,11× | 0,17 | décodeur |
| processeur | 1 | 1 | — | — | — | processeur |

Coûts mesurés, en ms par million de pixels :
- **HEVC 10 bits décodé** : 0,69 au débit lourd (40 Mb/s), 0,53 au léger (12 Mb/s) ;
- **encodage avec tons** : 1,81 ;
- **H.264 décodé** : 1,12 (lourd), 0,97 (léger) ;
- **encodage sans tons** : 1,89.

Les constantes de `n100.go` (0,466, 0,408 et 1,72 ms/Mpx, budget 0,99) sont plus basses que les mesures. Le modèle n'admet donc rien de plus que la règle d'avant sur le N100 : « film courant » = « remux lourd » (4 en 4K, 6 en 1080p). C'est ce que la recherche sur le partage avait trouvé : 6 sur 12 est le vrai plafond de cette puce.

Remesuré à 04:16 (banc interrompu, ci-dessous) : coûts identiques à 2 % près, mais 3 en 4K au lieu de 4 (vitesse 1,47× à 3). **Le compte 4K du N100 hésite entre 3 et 4** d'un banc à l'autre : il est au seuil de 1,1×.

**Douze spectateurs, un toutes les 30 s, 8 min chacun (Forrest, Interstellar, Heart).**

| Mode | Servis | Refusés | Attente | Puce occupée (moy.) | Processeur (moy.) | Écrit | Temp. max | FFmpeg max |
|---|---|---|---|---|---|---|---|---|
| équilibré | 6 | 6 | 0,1 s (1 coupure) | 68 % | 1,23 | 2 882 Mo | 71 °C | 6 |
| max | 6 | 6 | 0,2 s (2 coupures) | 68 % | 1,22 | 2 943 Mo | 73 °C | 6 |
| éco (budget 70 %) | 5 | 7 | 0 | 54 % | 0,95 | 2 470 Mo | 70 °C | 5 |

- **Max ne fait plus attendre** : la version 273b3734 y avait admis 9 spectateurs, avec 268 s d'attente pour tous. Les 6 refus viennent tous de « load » : l'iGPU plein par la somme de ses coûts (58a85703), l'hybride borné à 0 par le banc.
- **Éco sert un spectateur de moins, sans aucune coupure.** La puce est occupée 54 % du temps au lieu de 68 %, le processeur travaille 23 % de moins, et il y a 16 % de travail de conversion en moins. Le 5ᵉ spectateur (Interstellar) a été refusé, le 6ᵉ (Heart, plus léger) accepté : c'est le budget en coût, pas en places.
- Estimations de la page, après le banc de 04:00 : éco 2 en 4K / 4 en 1080p ; équilibré 3–4 / 6 ; max 4–5 / 7 (le processeur compté en plus).
- **Verdict de partage** : l'iGPU reçoit `no_gain` (« n'ajoute personne ici, la puce est limitée par son débit »), et les trois modes ont désormais le rendu des places éteint sur le N100.

**Redémarrage, puis banc demandé à la main et interrompu (04:14–04:22).**
- Après un redémarrage, **le banc n'est pas relancé** : il est gardé, et rien n'est dû.
- Déroulé du banc demandé à la main :
  1. POST `/admin/transcoding/bench` à 04:16:15 (202) ;
  2. un spectateur à 04:16:37, jusqu'à 04:19:08 ;
  3. le banc est gardé à 04:22:38.

  Seul, il dure moins de 2 min. Il a donc attendu la fin de la lecture, puis les 2 min de calme (`benchQuiet`), avant de tout reprendre. La tâche est restée à sa première tentative.
- **Le journal ne disait pas qu'il s'était arrêté** : la lecture était arrivée pendant la fabrication des échantillons, avant toute étape, et `waitIdle` attendait en silence. Il le dit depuis fe5ac923 (« bench waits for no one to watch », puis « bench goes on »).

**Pas encore mesuré** : la tour.

### Le portable : le banc par film, le verdict de partage et les trois modes (2026-12-10, matin)

**Conditions.** Portable de l'utilisateur sous Ubuntu installé (noyau 7.0.0-44, pilote Nvidia 620.73), Ryzen 5 5600H (12 fils) avec sa Vega (renderD128, radeonsi), RTX 3050 Laptop. Notre FFmpeg 9.1 (`/opt/pf/formats-v2/rel/out-amd64`, copié). Service utilisateur `pf-modes` sur 127.0.0.1:8197, données neuves à chaque mode. Branche `claude/modes-energie-banc` : fe5ac923 pour équilibré, c29365b1 (rendu des places chaîne par chaîne) pour max et éco. Films longs de `~/pfdev/films-long` : Forrest et Interstellar 4K HDR10, Heart 4K SDR, ~12 min chacun. Scripts et résultats dans `~/pfmodes` et `~/pfmodes/notes`. Watts : ceux du banc (le compteur de chaque chaîne) ; pendant les runs, la RTX par `nvidia-smi`.

**Le banc : 3 min 00 s, trois chaînes.**

| Chaîne | 4K | 1080p | Hybrides | Vitesses 4K / 1080p | Watts repos → plein | Limite | Partage |
|---|---|---|---|---|---|---|---|
| RTX 3050 | 8 | 8 | 0 | 1,65× / 2,13× | 20 → 63 W | sessions NVENC | **+4 spectateurs** |
| Vega | 2 | 6 | 1 | 1,69× / 1,22× | 13,5 → 30 W | décodeur | n'ajoute personne |
| processeur | 2 | 3 | — | 1,62× / 2,69× | non lus | processeur | — |

Remesuré pour éco à 09:24 : mêmes comptes, vitesses à 3 % près, watts 21 → 66 W (RTX) et 11,8 → 31 W (Vega).

Mesures du coût sur la RTX, en vitesse totale (secondes de film par seconde, somme des 8 conversions ; conversion complète / décodage seul) :

| Source | Débit lourd | Débit léger |
|---|---|---|
| 4K HDR10 | 13,3 / 13,0 | 16,5 / 16,5 |
| 1080p H.264 | 17,0 / 22,5 | 17,1 / 27,6 |

À 8, chaque conversion garde encore 1,65× en 4K : c'est le nombre de sessions NVENC qui borne la carte, pas son temps. **C'est le cas où le partage des places sert**, et le banc le dit (`helps`, +4). La Vega, bornée par son décodeur comme l'iGPU du N100, reçoit `no_gain`.

**Douze spectateurs, un toutes les 30 s, 8 min chacun.**

| Mode | Servis | Attente | Chaînes | RTX moy. (max) | RTX occupée / enc. / déc. | Vega occupée | Processeur | Écrit | Temp. max |
|---|---|---|---|---|---|---|---|---|---|
| équilibré | 12 | 0 | RTX seule, 17 places rendues et prêtées | 45 W (75 W) | 33 % / 51 % / 47 % | 0 | 1,03 fil | 8 991 Mo | 84 °C |
| max | 12 | 0 | 8 RTX + 4 Vega, rien rendu | 37 W (74 W) | 24 % / 37 % / 33 % | 17,5 % | 1,54 fil | 8 697 Mo | 91 °C |
| éco (70 %) | 2 | 0 | Vega seule | 7,9 W (18 W), la carte endormie | 0 | 15 % | 0,43 fil | 786 Mo | 62 °C |

- **Le partage des places tient ce que le banc annonce** : en équilibré, la RTX seule sert les 12, au-delà de ses 8 sessions, sans aucune attente (17 places rendues, 17 prêtées, 17 reprises).
- **Max sert les 12 sur deux puces** et n'a rien eu à rendre. La Vega, `no_gain`, ne rend jamais ses places même quand le partage est allumé pour la RTX (c29365b1). Le processeur et la chaleur montent (91 °C au plus).
- **Éco ne garde que la Vega, à 70 %** : 2 spectateurs, 10 refusés, comme l'annonce la page (« 1 à 2 lectures 4K HDR », « 4 à 5 en 1080p »). La RTX reste endormie : 7,9 W en moyenne au lieu de 37 à 45 W, et 29 °C de moins au plus chaud. C'est le choix du propriétaire : éco refuse plutôt que d'allumer la carte.
- Estimations de la page après le banc : éco 1–2 en 4K, 4–5 en 1080p, 11,8 → 31 W ; équilibré 12 / 12, 21 → 66 W ; max 16–17 / 21–22, 33 → 142 W.

**La page d'administration** (tunnel SSH, compte d'essai créé sur ce serveur ; captures dans le dossier de travail de la session) :
- en français et en anglais, sous chaque chaîne : « Partage des places : +4 spectateurs. » / « Place sharing: +4 viewers. » sur la RTX, « … n'ajoute personne ici, la puce est limitée par son débit. » / « … adds nobody here, the chip is limited by its throughput. » sur la Vega ;
- la carte d'éco dit « Chaque puce utilisée à 70 % au plus » / « Each chip used at 70 % at most », et le détail « Part de chaque puce utilisée » / « Share of each chip used » propose 50 à 100 % ;
- 9 conversions sur la RTX (mesurée à 8) : la page refuse d'elle-même (« Un nombre de 1 à 8, ce que la mesure a vu tenir ») et l'API répond 422 ; un budget de 40 % : 422.

**Pas encore mesuré** : la tour (GTX 1080) ; max sur le portable avec un partage qui devrait servir (plus de 12 spectateurs).
## NDK r27d et r30 pour les applications (2026-12-10)

La veille signalait **r27d**, une version corrective de notre r27c, et **r30**, un nouveau NDK. `apps/ffmpeg-audio/build.sh` passe à r27d (a310fa02). r30 est évalué, pas épinglé.

**Conditions.** Portable Ubuntu 26.04 (Ryzen 5 5600H), hors Docker, 8 fils (`taskset -c 0-7`). FFmpeg 9.1, Media3 1.11.1, API minimale 26, et les mêmes options qu'aujourd'hui. Les paquets viennent de dl.google.com, et leur SHA-1 est celle des publications GitHub :
- r27d : SHA-256 `601246087a682d1944e1e16dd85bc6e49560fe8b6d61255be2829178c8ed15d9` (clang 18.0.4, r522817d) ;
- r30 : SHA-256 `753611f410d002cfcd3f3dc2ef49aad532089d3180b436c060a90bf0fcb64df2` (clang 21.0.0, r574158c).

Une construction complète prend 112 s avec r27d et 115 s avec r30.

**`libffmpegJNI.so` après `llvm-strip`, en octets :**

| ABI | r27c | r27d | r30 | r30 / r27d |
|---|---|---|---|---|
| arm64-v8a | 4 694 736 | 4 694 736 | 4 507 032 | −187 704 (−4,0 %) |
| armeabi-v7a | 4 042 404 | 4 042 404 | 3 956 972 | −85 432 (−2,1 %) |
| x86_64 | 5 074 256 | 5 074 256 | 4 934 096 | −140 160 (−2,8 %) |

**r27d = r27c pour le code.** Sur les trois ABI, `.text`, `.rodata`, `.data`, `.data.rel.ro` et `.dynstr` sont identiques octet pour octet. Seuls 28 octets changent : la note build-id et la note qui porte le nom du NDK. Les segments LOAD sont les mêmes, alignés sur 0x4000 (16 Ko).

**r30 garde l'alignement 16 Ko** sur les trois ABI (LOAD à 0x4000). Les dépendances restent libandroid, liblog, libm, libdl et libc. Son `.text` est plus petit : clang 21 compile autrement.

**Le décodage est identique bit pour bit sur les trois NDK.** La `.so` Android ne se charge pas hors d'Android. J'ai donc lié un petit décodeur statique (`dectest.c`, libavcodec seul, un fil) aux `libavcodec.a`, `libswresample.a` et `libavutil.a` que chaque construction met dans la `.so`. Il a tourné sous qemu-aarch64 et qemu-arm, et en natif pour x86_64. Le bionic 32 bits refuse un PID au-delà de 65535 : il tourne donc dans un espace de PID à part. Les paquets ont été extraits par un FFmpeg 9.1 natif. Il y a 17 flux, et pour chacun une MD5 par image et une MD5 de toute la sortie. Les 17 sommes sont les mêmes pour r27c, r27d et r30, sur chaque ABI. Les flux :
- audio fabriqué en 5.1 (bruit rose et sinus) : AC-3, E-AC-3, DTS, TrueHD, MLP, FLAC 24 bits, ALAC, AAC ;
- MP2 lu par le décodeur `mp3` ;
- 600 trames AC-3 d'un vrai film ;
- H.264 8 bits : trois sources du portable, dont 150 images d'un film ;
- HEVC Main 10 : deux sources ;
- MPEG-2 : 720×576 ;
- MPEG-4 Part 2 : B-frames, qpel, 4MV.

FLAC, TrueHD et MLP rendent tous la même somme, celle du PCM d'origine. Entre ABI, les sommes diffèrent pour les décodeurs flottants et pour l'IDCT NEON de MPEG-2 et MPEG-4 : c'est attendu, et c'est pareil avec les trois NDK.

**Ce qui n'a pas été vérifié :**
- VC-1 et H.264 10 bits : aucun échantillon sur la machine, et FFmpeg n'a pas d'encodeur pour en fabriquer ;
- un vrai MP3 (couche III) ;
- le code JNI de Media3 et le nôtre (`ffmpeg_video_jni.cc`), et le chargement par le lieur d'Android ;
- la vitesse sur un appareil. Sous qemu, elle ne dit rien.

Pour r27d, le code identique couvre tout cela. Pour r30, il reste à le vérifier.

**r30, ce qu'il change pour nous.** Il construit sans rien changer à `build.sh`, avec les mêmes avertissements de FFmpeg (un `unused label` dans `h263dec.c`, `pkg-config` absent). Les avertissements de dépréciation de CMake disparaissent : son fichier de chaîne demande CMake 3.10 ou plus. API minimale 21 (la nôtre est 26), maximale 37. Les ABI sont les mêmes qu'en r27 : armeabi-v7a, arm64-v8a, riscv64, x86, x86_64. Aucune n'est retirée, armeabi-v7a comprise. Entre r27 et r30, les notes de r28, r29 et r30 annoncent :
- **r28 :** alignement 16 Ko par défaut, et `PAGE_SIZE` n'est plus défini en arm64 et x86_64. Nous le faisions déjà, par `ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON` et `-z max-page-size=16384`. libc++ porte ses informations de débogage, mais `llvm-strip` les retire. Les en-têtes binder hors NDK sont retirés, et nous ne nous en servons pas ;
- **r29 :** `llvm-lipo` est retiré, et nous ne nous en servons pas ;
- **r30 :** LLVM r574158c, dont un compilateur qui pouvait boucler en `-O3` sur ARM (issue 2215) et une mauvaise compilation avec références et pointeurs (issue 2225). L'API maximale passe à 37.

**Recommandation.** r27d est pris. Passer à r30 est sans risque de construction, et les bibliothèques gagnent 2 à 4 %. Mais son code est neuf (clang 21) : il faut le mesurer avant de l'expédier. Le travail :
1. changer `NDK` et `NDK_SHA256` dans `build.sh` ;
2. construire ;
3. relire un film sur le Pixel 9 Pro et sur la TV de référence en armeabi-v7a, avec un VC-1 et un H.264 10 bits ;
4. comparer le temps de décodage logiciel 1080p avec r27d sur le Pixel 9 Pro, comme pour l'ADR 0042.

Rien d'autre à changer. Les trois jeux de `.so` sont gardés sur le portable, dans `/opt/pf/ndk-eval/so/{r27c,r27d,r30}/`.

### Essai sur le Pixel 9 Pro, puis passage à r30 (2026-12-10)

Le propriétaire a décidé de passer à r30 après un essai sur son Pixel 9 Pro. L'essai est passé : `build.sh` épingle r30 (3f627295).

**Constructions.** Sur le portable, `build.sh` a été relancé tel quel avec r27d, puis avec r30 seul changé (`taskset -c 0-7`, dans `/opt/pf/ndk-eval/`). Les trois `.so` de chaque NDK sont identiques octet pour octet à celles de l'évaluation : la construction est reproductible. `dectest.c` a été compilé pour arm64, API 26, par le clang de chaque NDK. Il est lié en statique aux `libavcodec.a`, `libswresample.a` et `libavutil.a` de sa construction.

**Flux.** Les flux de l'évaluation n'étaient plus sur le portable. J'en ai refait, tous synthétiques, avec un FFmpeg 9.1 natif et notre FFmpeg du serveur (libx264, libx265, LAME) :
- son : AC-3, E-AC-3, DTS, TrueHD, MLP, FLAC 24 bits, ALAC et AAC, tous en 5.1 (bruit rose, sinus, bruit brun sur le LFE) ; MP2 lu par le décodeur `mp3` ;
- **un vrai MP3** (couche III, LAME, 192 kb/s) ;
- vidéo 1080p30, 300 images, avec du grain : H.264 High 8 bits (29 Mb/s), **H.264 High 10** (29 Mb/s) et HEVC Main 10 (18 Mb/s) ;
- H.264 10 bits 1080p d'une mire (250 images), H.264 à pyramide de B et 16 références, MPEG-2 720×576, MPEG-4 Part 2 (qpel, 4MV, B).

Cela fait 17 flux.

**Sommes : identiques.** Les 17 flux ont été décodés sur le téléphone avec 1 fil puis avec 4 fils. La sortie complète, une MD5 par image, est la même avec r27d et r30, et la même sur 1 et 4 fils. FLAC, TrueHD et MLP rendent la même somme, celle du PCM d'origine.

**Vitesse.** Les conditions :
- décodage seul, sortie jetée ;
- 5 tours, l'ordre r27d/r30 alterné à chaque tour, 2 s entre deux passes ;
- 1 fil épinglé sur le cœur X4 (`taskset 80`) ;
- 4 fils libres, comme l'application (`MAX_THREADS = 4`).

Le téléphone était **sur batterie** (58 %, pas de chargeur branché) et écran allumé sur l'écran de verrouillage. Sans écran allumé, le téléphone en veille suspend les processus de `adb shell`. Le propriétaire a déverrouillé et utilisé son téléphone pendant une partie de la série (dernière activité vers 04 h 12, série de 04 h 00 à 04 h 17) : le repos n'est pas garanti. Au départ : peau 31 °C, cœurs 35 °C, batterie 30,4 °C. À la fin, la peau était à 37 °C et la batterie à 36 °C.

Médiane en ms (min–max) :

| Flux | Fils | r27d | r30 | r30 / r27d |
|---|---|---|---|---|
| H.264 8 bits 1080p, 300 images | 1 | 7 372 (7 340–7 374) | 7 351 (7 316–7 370) | −0,3 % |
| H.264 8 bits 1080p | 4 | 5 066 (5 024–5 265) | 5 180 (5 092–5 427) | +2,3 % |
| H.264 10 bits 1080p, 300 images | 1 | 11 849 (11 769–11 877) | 11 775 (11 684–11 860) | −0,6 % |
| H.264 10 bits 1080p | 4 | 8 758 (7 754–9 731) | 8 670 (7 584–9 188) | −1,0 % |
| HEVC Main 10 1080p, 300 images | 1 | 16 485 (12 583–18 671) | 16 385 (12 428–18 331) | −0,6 % |
| HEVC Main 10 1080p | 4 | 10 091 (9 115–11 429) | 11 394 (9 892–11 570) | +12,9 % |
| DTS 5.1, 60 s | 1 | 698 | 696 | −0,3 % |
| TrueHD 5.1, 60 s | 1 | 903 | 867 | −4,0 % |
| E-AC-3 5.1, 60 s | 1 | 462 | 502 | +8,7 % |

**Lecture des chiffres.** Sur un fil épinglé, r30 va aussi vite que r27d, à moins de 1 % près, sur les trois vidéos. Ce sont les seules mesures qui comparent le code des compilateurs.

Les mesures sur 4 fils dépendent de l'ordonnanceur. Les écarts d'un tour à l'autre y vont jusqu'à 25 %.

HEVC sur 4 fils, tour par tour : +10,7 %, −2,0 %, +20,9 %, +5,9 %, −0,3 %. Les plages se recouvrent, et le téléphone chauffait au fil des tours : sur un fil, HEVC passe de 12,5 s à 18,6 s entre le premier et le dernier tour. Ce n'est pas un écart établi, mais pas une égalité prouvée non plus.

Ce cas ne touche pas l'application sur ce téléphone : il décode HEVC en matériel. Le format logiciel qui compte ici, H.264 10 bits, est égal sur 4 fils (−1,0 %).

Les sons durent moins d'une seconde : le lancement du processus pèse autant que le décodage.

Une seconde série devait mesurer HEVC et H.264 8 bits sur 4 fils, en 9 tours avec 8 s de pause, et E-AC-3 en 9 tours. Elle n'a pas abouti : le débogage sans fil s'est coupé avant (le téléphone est passé hors ligne, et son service mDNS a disparu).

**L'application avec r30.** J'ai construit l'APK de débogage (`:mobile-android:assembleDebug`, 0.3.15) dans un arbre propre de main (100ff8c7). Son `apps/ffmpeg-audio/out/` vient de la construction r30, et les trois `libffmpegJNI.so` de l'APK ont les sommes de r30.

Elle a été installée en `dev.protoflix.mobile.debug`, par-dessus la 0.3.12 déjà là, signée de la même clé. Le serveur était jetable : le binaire Linux de `git archive HEAD server`, dans `protoflix-mobile-test:ffmpeg` (ffprobe 7.1.5), avec `--cpus 2 --memory 1g`, les médias en lecture seule, `adb reverse` et `localhost:8096`. Le serveur a dû écouter sur `0.0.0.0` dans le conteneur (`PROTOFLIX_HTTP_ADDR`), sinon le port publié ne répond pas.

Huit films synthétiques de 60 s : la mire de `testsrc2` (horloge et numéro d'image incrustés) en H.264 720p, avec une piste son chacun. Le H.264 10 bits est en 1080p, avec son en AAC. Le panneau « À propos de cette lecture » dit « Lecture directe » : le fichier part tel quel. Pour chaque film :
- logcat dit quel décodeur Android est alloué ;
- `libffmpegJNI.so` est chargée depuis l'APK (`nativeloader`) ;
- une piste AudioTrack de l'application est active ;
- l'horloge incrustée avance au rythme réel ;
- un saut à 75 % reprend l'image et le son ;
- une capture est gardée.

Les résultats :

| Format | Qui décode sur le Pixel 9 Pro | Image, son, saut |
|---|---|---|
| DTS 5.1 | **FFmpeg (r30)** : aucun décodeur Android alloué | OK |
| TrueHD 5.1 | **FFmpeg (r30)** | OK |
| MP2 | **FFmpeg (r30)**, décodeur `mp3` | OK |
| H.264 High 10 1080p | **FFmpeg (r30)** : `c2.exynos.h264` et `c2.android.avc` refusent le profil (NoSupport avc1.6E) ; les 1 500 images passent, jusqu'à la fin | OK |
| AC-3 5.1 | Android : `c2.dolby.eac3.decoder.ac3` | OK |
| E-AC-3 5.1 | Android : `c2.dolby.eac3.decoder.eac3` | OK |
| FLAC 24 bits 5.1 | Android : `c2.android.flac.decoder` | OK |
| MP3 | Android : `c2.android.mp3.decoder` | OK |

Le matériel passe d'abord (ADR 0042) : sur ce téléphone, AC-3, E-AC-3, FLAC et MP3 ne passent pas par notre FFmpeg dans l'application. Les sommes natives ci-dessus couvrent leurs décodeurs FFmpeg.

Pendant toutes ces lectures, logcat ne montre ni plantage, ni exception, ni signal pour l'application.

**Ce qui reste à vérifier :**
- VC-1 : aucun échantillon, et FFmpeg n'a pas d'encodeur ;
- le son entendu : la lecture a été suivie par adb, sans oreille ; une piste active et une horloge au rythme réel le laissent supposer ;
- la seconde série sur 4 fils (HEVC surtout), téléphone sur secteur et au repos, sans écran allumé si possible ;
- armeabi-v7a sur la TV de référence (non utilisée ici) ;
- AC-3 et E-AC-3 par notre FFmpeg dans l'application, sur un appareil sans décodeur Dolby ;
- l'émulateur x86_64.

### Le portable : la Vega seule à 4 et à 6 places (2026-12-10, fin de matinée)

Demandé par le propriétaire : combien la Vega tient au plus, et si elle chauffe.

**Conditions.**
- **Machine et logiciel :** les mêmes qu'au-dessus (binaire c29365b1).
- **Réglage personnalisé :** toutes les cartes, la RTX coupée (`disabled: nvidia`), le processeur éteint, ni hybride ni partage, 100 %. La Vega est bornée à 4, puis à 6 places.
- **Données :** neuves à chaque passage, le banc refait d'abord.
- **Spectateurs :** un toutes les 30 s, 8 min chacun : 6 pour 4 places, 8 pour 6 places. Les films tournent : Forrest, Interstellar, Heart, tous des sources 4K, convertis en 1080p H.264.
- **Ce qui est lu, chaque seconde :**
  - la Vega : `gpu_busy_percent` (ne compte pas son décodeur) et sa température `edge` ;
  - la puce entière, processeur compris : `power1_input` d'amdgpu ;
  - `Tctl` (k10temp) ;
  - la RTX endormie : `nvidia-smi`.
- **Fichiers :** `~/pfmodes/notes/*vega-4*` et `*vega-6*`.

| Places | Servis | Refusés (503) | Attentes du lecteur | Puce entière moy. (max) | Vega occupée | Tctl max | Vega max |
|---|---|---|---|---|---|---|---|
| 4 | **4** | 2 | **aucune** | 16,9 W (40 W) | 26 % | 62 °C | 47 °C |
| 6 | 6 | 2 | **4 sur 6** : Heart 10,4 s et 42,1 s, Interstellar 35,1 s, Forrest 3,0 s | 17,8 W (42 W) | 36 % | 67 °C | 50 °C |

Par nombre de conversions en même temps (passage à 6 places) :

| En cours | Puce entière | Vega occupée | Tctl moy. (max) |
|---|---|---|---|
| 1 | 14,5 W | 14 % | 52 °C (60 °C) |
| 2 | 14,3 W | 25 % | 56 °C (63 °C) |
| 3 | 18,7 W | 32 % | 60 °C (67 °C) |
| 4 | 17,5 W | 39 % | 61 °C (65 °C) |
| 6 | 18,6 W | 40 % | 61 °C (64 °C) |

- **À 4, la Vega tient**, sans une seule attente en 8 min. Elle ne coûte qu'environ 3 W de plus qu'à 2 : 17,4 W contre 14,3 W, puce entière.
- **À 6, elle ne suit plus.** Quatre spectateurs sur six attendent, jusqu'à 42 s pour Heart. Pourtant la puce ne prend qu'un watt de plus : c'est le décodeur qui borne, pas le calcul ni la chaleur.
- **La chaleur n'est pas la limite.** Au plus chaud, Tctl est à 67 °C et la Vega à 50 °C, très loin des 91 °C du mode max avec la RTX.
- **Le banc est prudent en 4K.** Il annonce 2 places pour des sources 4K, et 4 ont tenu. Il les compte avec une marge (1,5×). Le passage à 5 n'a pas été fait.

### N100 : le spectateur de trop, la limite qui suit la vitesse, deux appareils d'un compte (2026-12-10, midi)

**Conditions.**
- **Machine :** le N100 du collègue, service utilisateur `pf-v3` sur 127.0.0.1:8197.
- **Données :** une copie neuve de `~/cmp/pf-data`, le banc refait au premier démarrage puis gardé. Mode équilibré.
- **FFmpeg :** notre 9.1, `~/v3/ffnew`.
- **Binaires,** de la branche `claude/transcodeur-capacite` :
  - f0670e89, avec la limite qui suit la vitesse ;
  - 9321231e, le même sans cette limite ;
  - aea6817b^, le verrou du compte sur tout le démarrage.
- **Films :** les versions longues de Forrest, Interstellar et Heart.
- **Fichiers :** scripts et résultats dans `~/v3/cost/n100cap.sh` et `~/v3/notes` (`twostart.txt`, `*cap-heart-*`, `*cap-bal12*`).

**Le spectateur de trop.** Douze spectateurs, un toutes les 30 s, 8 min chacun, films en alternance (f0670e89) :
- **6 sont servis**, avec une seule attente de 0,1 s ;
- **les 6 suivants reçoivent un 503** `resources_exhausted` (« too many conversions are running on the server »), sans prendre le processeur. Le banc ne le voit pas tenir à côté de l'iGPU ;
- le processeur est à 1,25 cœur en moyenne, 73 °C au plus.

Les clients montrent ce refus comme « Le serveur est plein » (c8173205).

**Heart à 8, avec et sans la limite qui suit la vitesse.** Dix spectateurs de Heart 4K SDR, un toutes les 20 s, 8 min chacun :

| Binaire | Servis | Refusés | Attentes | Vidéo moy. | Temp. paquet max | Limite déclenchée |
|---|---|---|---|---|---|---|
| sans (9321231e) | 8 | 2 | 3 × 0,2 à 0,7 s | 0,82 | 73 °C | — |
| avec (f0670e89) | 8 | 2 | 3 × 0,2 à 0,7 s | 0,82 | 68 °C | jamais |

À la température de ce jour, la limite ne change rien. Elle n'a refusé personne à tort, mais aucun gain n'est mesuré non plus : aucune conversion n'est passée sous le temps réel pendant 20 s. Il faudrait un boîtier plus chaud (été, sans aération) pour la voir agir.

**Deux appareils d'un même compte** lancent une conversion d'Interstellar au même instant (6 tours, temps de la requête de démarrage) :

| Binaire | Premier | Second |
|---|---|---|
| verrou sur tout le démarrage (aea6817b^) | 0,40-0,41 s | **1,00-1,05 s** |
| verrou jusqu'à la session gardée (aea6817b et suivants) | 0,59-0,66 s | **0,59-0,66 s** |

Le second n'attend plus le FFmpeg du premier : 0,4 s de gagné pour lui. Les deux démarrent ensemble, chacun un peu plus lent que seul.

### Le portable : une seule carte pleine, le processeur ne prend plus de spectateur qui cale (2026-12-10, après-midi)

**Conditions.**
- **Machine et logiciel :** le même portable et le même FFmpeg qu'au-dessus. Binaire f0670e89 (`claude/transcodeur-capacite`).
- **Réglage personnalisé :** une seule carte (la RTX), processeur et hybride allumés, pas de partage des places, 100 %. Données neuves, le banc fait d'abord : RTX 8 places, 0 hybride ; processeur 2,69× en 1080p.
- **Spectateurs :** douze, un toutes les 5 s, 5 min chacun, films en alternance.
- **Fichiers :** `~/pfmodes/runone.sh`, `~/pfmodes/notes/*one*`.

**Résultat :**
- **8 servis sur la RTX, aucune attente.**
- **Les 4 suivants reçoivent un 503** `resources_exhausted`. Aucun ne part en hybride, puisque le banc dit 0 pour la RTX. Aucun ne part sur le processeur seul : 2,69 / (1 + 8 × 0,25) = 0,90, sous les 1,1× gardés.
- **Mesures :** RTX à 40 W en moyenne (74 W au plus), Tctl 77 °C au plus.

Le 2026-12-01, ce même chemin laissait passer 3 spectateurs au-delà de la carte : 1 hybride et 2 sur le processeur seul, qui calaient à 0,87-1,07×. Ils sont maintenant refusés proprement.

## V2 : formats, sous-titres, TV en direct (2026-12-10)

Chapitre « Formats, sous-titres, TV en direct » de la feuille de route V2, avec H-4 et SON-6 de `PLAN-V2.md`. Machine : la tour (Ryzen 7 5700G, Windows 11), FFmpeg 9.0.2 de winget pour les essais côté serveur, sans la carte.

### TV en direct : le premier segment d'une chaîne MPEG-TS

**Le banc** (`server/internal/livetv/firstseg_bench_test.go`, `PROTOFLIX_LIVE_BENCH=1`) :
- une chaîne de test : mire 1080p25 en H.264 à 6 Mb/s (x264 veryfast) et AC-3 384 kb/s, en MPEG-TS, 40 s ;
- trois groupes d'images : une image clé toutes les 1, 2 et 5 s ;
- envoyée dans le tube de FFmpeg à son propre rythme, comme le serveur le fait pour une chaîne IPTV, et rejointe à 30, 55 et 80 % d'un groupe d'images (une chaîne qu'on allume en cours de route) ;
- les arguments du serveur (`FFmpegArgs`, vidéo copiée) ;
- on mesure le temps jusqu'au premier segment listé dans la playlist. Une passe par cas.

**Avant :** 5,11 à 5,22 s pour une image clé toutes les 1 ou 2 s, quel que soit le point d'entrée. FFmpeg lisait d'abord 5 s de chaîne pour connaître ses flux (`analyzeduration` par défaut), et rien ne sortait avant.

| Image clé toutes les | avant | analyse de 1 s | et premier segment de 1 s (retenu) |
|---|---|---|---|
| 1 s | 5,11 · 5,12 · 5,22 | 2,15 · 4,02 · 2,78 | **1,31 · 1,92 · 1,65** |
| 2 s | 5,16 · 5,17 · 5,19 | 3,76 · 3,25 · 2,75 | **3,75 · 3,25 · 2,76** |
| 5 s | 6,33 · 7,59 · 8,86 | 6,38 · 7,58 · 8,86 | 6,32 · 7,57 · 8,87 |

Temps en secondes, entrée à 30 · 55 · 80 % du groupe d'images. Avec une analyse de 0,5 s et `probesize` à 500 Ko : pareil qu'avec 1 s, à 0,1 s près sauf un cas (4,02 → 2,86).

- **Ce qui change :** `-analyzeduration 1000000` devant le tube, et `-hls_init_time 1`. Le premier segment se coupe à la première image clé après 1 s au lieu de 2 s.
- **Ce qui reste :** la vidéo est copiée, donc on attend l'image clé de la chaîne. Avec une image clé toutes les 5 s, on reste à 6 à 9 s. Jellyfin réencode, d'où ses 3,3 s sur la chaîne du banc portable (plus haut). Pour faire aussi bien, il faudrait réencoder les chaînes à long groupe d'images (sur la carte), ou au moins leurs premières secondes. Ce n'est pas fait.
- **À refaire sur le portable :** la chaîne du 1er décembre face à Jellyfin. Le banc ci-dessus n'est pas celui-là.

### TV en direct : les images clés sur le temps (H-4)

Avant, l'encodeur avait `-g 50`, ce qui suppose 25 images/s. Maintenant, `-force_key_frames expr:gte(t,n_forced*2)`, avec `-g 300` comme plafond, et `-forced_idr 1` pour QSV (NVENC l'avait déjà).

Test `TestLiveKeyFramesFollowTime` (x264, mire, 10 s) : chaque segment dure 2,00 s à 25, 50 et 29,97 images/s. Avec `-g 50`, on avait des segments de 3,3 s à 29,97 images/s et deux fois trop d'images clés à 50 images/s.

Les chemins VA-API, MFC (Pixel) et AMF ont le même réglage, mais ne sont pas essayés ici.

**Sur le Pixel 6, avec le MFC (2026-12-10, 06:02).** France 2 en multiposte de la Freebox (RTSP, H.264 1440×1080 entrelacé à 25 images/s), réencodée comme le fait le serveur : `h264_v4l2m2m`, désentrelacement et `scale_g2d`, FFmpeg du serveur d'essai (main d462c40c), personne d'autre ne regardait. `TestLiveFirstSegmentRTSP`, 3 passes de 8 segments chacune. Le premier segment arrive en **2,24 à 2,28 s**, et les 24 segments durent tous **2,000 s** : le MFC suit les images clés imposées. Le premier segment fait 2 s, pas 1 : `-hls_init_time 1` ne coupe qu'à une image clé, et la deuxième image clé forcée tombe à 2 s. En forcer une à 1 s ferait gagner environ une seconde au changement de chaîne (à essayer).

### TV en direct : le son comme en lecture (SON-6)

Avant : `-ac 2`. Maintenant, le filtre de la lecture :
- `aresample=rematrix_maxval=8:out_chlayout=stereo` ;
- `alimiter=limit=0.891:level=false:latency=true`.

Pas de voix centrale relevée : une chaîne sert tous les spectateurs, alors que la voix relevée est un réglage de compte.

Mesure : bruit rose à 0,9 sur les six voies d'un AC-3 5.1 à 448 kb/s, ramené en stéréo, crête relevée en PCM flottant avant l'AAC :
- **`-ac 2` : +4,18 dBFS**, donc écrêté à la lecture (RMS −8,8 dB) ;
- **le filtre : −1,00 dBFS** (RMS −10,4 dB).

Après l'AAC à 192 kb/s, quelques crêtes repassent à 0 dBFS dans les deux cas : 203 échantillons contre 390. C'est le comportement de l'encodeur, le même qu'en lecture.

Test : `TestLiveAudioFoldHoldsThePeaks`.

### HLS avancée en entrée

- **`EXT-X-MEDIA`** : le tube ne porte qu'un flux. Le serveur prend donc la variante avec image dont le son est dans ses segments, plutôt qu'une variante dont le son est à part, qui se lirait muette. Sans une telle variante, rien ne change.
- **`EXT-X-PART`** : lu par segments entiers. Un test le vérifie.
- **SAMPLE-AES** : non, pour les raisons données dans `docs/design/tv-en-direct-par-tube.md` : DRM dans la plupart des cas, et il faudrait réécrire le TS.

### Formats écartés : la décision pour chacun

| Point | Décision | Pourquoi |
|---|---|---|
| Sous-titres dans les archives | **Fait** (2026-12-10, `downloads/archivesubs.go`) : archives, module torrent, clients torrent, dossiers déposés | Un `.srt`, `.ass`, `.ssa` ou `.vtt` d'une archive ZIP ou RAR, d'un torrent ou d'un dépôt de fichiers est rattaché à sa vidéo, une fois les vidéos importées : celle dont il reprend le nom (même dossier ou son `Subs`), celle dont le nom est son dossier (`Subs/Episode/2_English.srt`), ou la seule vidéo de l'archive. Il est importé à côté d'elle sous son nom final (`Film.fr.forced.srt`, `Film.2.English.srt`), où le catalogue le trouve avec sa langue. Le module torrent télécharge désormais aussi ces sous-titres (16 Mo au plus chacun) ; un client torrent garde sa copie. 64 sous-titres et 64 Mo au plus, 16 Mo chacun ; un sous-titre qui échoue ou dont le nom est pris reste dehors sans faire échouer le téléchargement. `.sup` et `.idx`+`.sub` restent jetés : le catalogue ne lit pas encore les sous-titres image séparés. |
| Vieux décodeurs à fuzzer | **Fait** le 2026-11-30 (plus haut, « Les décodeurs anciens ») | Gardés, confinés, passés par `fuzz/decoders.sh` : correctifs 0060 et 0061. À refaire à chaque version de FFmpeg, avec l'audit de chaque version majeure. |
| Musique de tracker (MOD, XM, IT, S3M) | **Non** | Il faudrait libopenmpt dans notre FFmpeg pour des fichiers presque absents des médiathèques. À rouvrir si un utilisateur en a une collection. |
| Audible (`aa`, `aax`) | **Non, définitivement** | Fichiers protégés : les lire demande la clé du compte, c'est contourner une mesure technique (L335-2-1). |
| Menus de DVD | **Non** | libdvdnav et libdvdread, plus des menus interactifs à refaire dans chaque client. Les VOB se lisent déjà. Une image ISO lue par son titre principal serait plus utile : ce serait un sujet à part. |
| AC-4 | **Pas maintenant** | Aucun décodeur dans FFmpeg 9.1, seulement un démuxeur. `watch.sh` le signalera quand FFmpeg en aura un. |
| AVS2, AVS3 | **Non** | libdavs2 et uavs3d, pour des flux de diffusion chinois qu'on ne trouve pas en médiathèque. Le CAVS (AVS1) est lu. |
| EVC | **Non** | libxevd, pour un codec presque pas utilisé. |
| LC3 | **Non** | liblc3. C'est le son Bluetooth LE, pas un format de fichier. |

### PGS dessinés sur la carte

Les sous-titres en image (PGS, VobSub, DVB) étaient incrustés par le processeur. L'image redescendait donc de la carte en mémoire, puis y remontait (`burnGraph`). Ils sont maintenant envoyés à la carte et dessinés par `overlay_cuda` (Nvidia) ou `overlay_vaapi` (VA-API) : `cardburn.go`, au démarrage l'essai `overlayCardWorks` (`Hardware.OverlayCard`). Sans eux, ou quand le HDR est gardé, rien ne change.

Conditions : le portable Ubuntu (Ryzen 5 5600H, RTX 3050 Laptop, pilote 620.73.04), notre FFmpeg 9.1 construit par `deploy/package/ffmpeg.sh` (Debian 12, amd64), avant (`out-base`, sans les filtres) et après (`out-new`). 30 s de chaque film, la piste PGS fabriquée (deux lignes de dialogue en boîtes blanches bordées de noir, 3 s affichées toutes les 5 s, au format du disque : 3840×2160 pour Heart, 1920×1080 pour Parfaits), 12 Mb/s en 1080p, décodage sur la carte. `TestBurnBench` (`burnbench_test.go`), 3 passes après une passe à froid écartée, machine au repos.

| Film | Avant : 1er segment · 30 s prêtes · processeur | Après | Jellyfin (2026-12-01, même portable) |
|---|---|---|---|
| Heart, 4K HEVC SDR → 1080p | 0,55 à 0,58 · 5,30 à 5,44 · 40,7 à 41,5 s | **0,42 à 0,44 · 2,93 à 2,98 · 11,3 à 11,4 s** | 0,78 · 1,38 |
| Les Parfaits, 1080p H.264 | 0,42 à 0,44 · 3,32 à 3,34 · 23,2 à 23,3 s | **0,36 · 1,92 à 1,93 · 6,6 à 6,7 s** | 1,12 · 0,80 |

- **Le premier segment** arrive désormais avant celui de Jellyfin. Les 30 s sont prêtes 1,8 fois plus vite qu'avant, avec 3,5 fois moins de processeur.
- **Jellyfin reste devant sur les 30 s entières** (1,38 s contre 2,94 s). Ce qui reste n'est plus l'incrustation : notre encodeur est réglé en `p4` (étape C, meilleure image) quand Jellyfin prend `p1`, et nous mettons à l'échelle en lanczos. C'est le même écart que sans sous-titres.
- **Le cache CUDA doit connaître le graphe.** Au premier essai, le premier segment arrivait à 7,1 s : le pilote compilait le PTX de `overlay_cuda`, et celui de `scale_cuda` en yuv420p avec lanczos, que le cache rempli au démarrage ne contenait pas (le pilote garde `scale_cuda` une fois par format et par algorithme). `warmCUDACache` les compile désormais aussi : 7,1 s → 0,43 s.
- **`overlay_cuda` ne pose une image transparente que sur du yuv420p,** pas sur du NV12 (« Can't overlay yuva420p on nv12 ») : sur Nvidia, l'image est mise à l'échelle en yuv420p, que NVENC prend tel quel.
- **Justesse :** `TestBurnInOnTheCard` (même taille, après un saut, canevas recadré, canevas SD) passe sur la RTX. `overlay_vaapi` passe à la main sur le Vega du même portable (renderD128) ; l'essai automatique y choisit la RTX.
- **Le reste de la chaîne ne change pas :** framemd5 identiques avant, après et avec libass (Parfaits, 3 s, mise à l'échelle 720p, libx264 `-threads 1`). Binaire `ffmpeg` : 23 059 952 → 23 088 624 octets (+28 ko) avec les trois filtres d'overlay.

#### N100 : d'où vient le processeur d'un canevas PGS 2160p, et le correctif (2026-12-10)

Heart (PGS au canevas 3840×2160, sortie 1080p) ne gagnait que 16 % avec `overlay_vaapi` sur le N100. Mesuré à la main, puis corrigé.

Conditions : Intel N100 (Ubuntu 26.04, noyau 7.0.0-44, iHD 26.3.5 du bundle, VA-API 1.24), bundle amd64 de la session V2 (`rel/out-amd64`, clé 1c2432282ea8e989, libass et overlays). Machine au repos (charge 0,0 à 0,3, aucun autre banc, conteneurs du collègue non touchés). Heart, 30 s (piste PGS fabriquée : une image de 187 ko toutes les 5 s, affichée 3 s). La commande du serveur, relevée par un faux `ffmpeg` qui la note : `-threads 1`, décodage VAAPI, `[0:0]scale_vaapi=w=1920:h=1080:format=nv12[base];[0:2]scale=w=1920:h=…:flags=bicubic,format=bgra,hwupload[sub];[base][sub]overlay_vaapi=…`, `h264_vaapi` `low_power` à 12 Mb/s. À la main : la même, entrée en fichier et sortie `-f null`. `/usr/bin/time`, 3 passes après une passe à froid écartée (écarts entre passes ≤ 0,1 s de temps et ≤ 0,5 s de processeur).

**Où va le processeur.** Pour isoler une étape, la branche du sous-titre est envoyée vers une seconde sortie (`wrapped_avframe`, `-f null`) au lieu de l'overlay ; la vidéo suit sa chaîne :

| Variante | 30 s prêtes | Processeur (u + s) |
|---|---|---|
| Chaîne complète (actuelle) | 11,87 à 11,96 s | **34,5 à 34,7 s** |
| Sans sous-titres (le plancher) | 4,69 à 4,86 s | 2,5 à 2,9 s |
| + décodage PGS et sub2video seuls | 4,86 à 4,87 s | 2,9 s |
| + `scale` 3840×2160 → 1920×1080 bicubique (bgra) | 7,91 à 7,95 s | **24,0 à 24,1 s** |
| + `scale`, `format=bgra`, `hwupload` (1920×1080) | 8,85 à 8,97 s | 26,0 à 26,6 s |
| + `format=bgra`, `hwupload` au canevas (3840×2160, 33 Mo) | 5,26 à 5,28 s | 4,4 à 4,5 s |

- **La mise à l'échelle par le processeur coûte ~21 s sur les ~32 s en trop.** sub2video sort 212 images en 30 s (une toutes les ~0,2 s, répétées par le « heartbeat » même quand rien ne change), en bgra 3840×2160 : environ 100 ms de processeur chacune, bgra vers bgra.
- **La conversion bgra ne coûte rien** : sub2video donne déjà du bgra. La « convertir avant la mise à l'échelle » ne change donc rien.
- **Envoyer les 33 Mo du canevas coûte ~1,5 s** pour les 212 images.
- Le reste (~8 s entre « scale + hwupload » à part et la chaîne complète) tient à l'overlay qui consomme ces images dans la chaîne ; il disparaît avec la mise à l'échelle (ci-dessous).

**Correctifs essayés**, même conditions. Le PSNR compare chaque candidat à la chaîne actuelle, image entière, après `hwdownload` (sans perte, avant l'encodeur), aux images 23 et 24 (0,96 s et 1,00 s, juste avant et à l'apparition d'un sous-titre), 36, 84 (sous-titre affiché), 95, 96, 97 (3,96 à 4,05 s, autour de sa disparition à 4,0 s), 156, 213 et 700 (29,2 s). Repère : la chaîne actuelle contre la vidéo sans sous-titres donne 22,7 à 24,1 dB là où le sous-titre est affiché.

| Candidat | 30 s prêtes | Processeur | PSNR contre l'actuelle |
|---|---|---|---|
| Actuelle | 11,87 à 11,96 s | 34,5 à 34,7 s | — |
| **A. Envoyé au canevas, `overlay_vaapi` met à l'échelle en posant (`w`, `h`)** | **5,83 à 5,88 s** | **4,8 s** | infini sans sous-titre ; **39,1 dB** avec (Y 37,3) |
| B. Envoyé au canevas, puis `scale_vaapi=…:format=bgra` | 6,09 à 6,15 s | 4,7 à 4,8 s | infini sans ; 31,9 à 32,1 dB avec (Y 30,2) |
| C. Processeur, `flags=fast_bilinear` | 7,64 à 7,65 s | 19,6 s | infini sans ; 30,6 à 30,7 dB avec |
| D. Images répétées écartées (`select='eq(n,0)+gt(scene,0)'`), puis la chaîne actuelle | 4,85 à 4,86 s | 4,5 à 4,6 s | temps changés (voir plus bas) |
| E. D, puis A | 4,81 à 4,82 s | 3,5 s | idem |

- **A est retenu.** Le gain vient de la mise à l'échelle par la puce. Les images sans sous-titre sont identiques à l'actuelle (aux mêmes temps, apparition et disparition comprises) ; avec, seule l'échelle du sous-titre diffère (39 dB sur l'image entière, place juste). `scale_vaapi` (B) coûte autant mais lisse moins bien.
- **Un format d'envoi moins cher :** `overlay_vaapi` ne pose qu'une image RGB avec alpha, et le canevas PGS est surtout transparent. Rien de mieux que bgra à essayer dans ce FFmpeg ; une fois la mise à l'échelle partie, l'envoi ne coûte que ~1,5 s.
- **D et E sont écartés.** Sans les images répétées, `overlay_vaapi` (framesync) attend l'image suivante du sous-titre avant de rendre la vidéo. Mesuré à `-readrate 1` sur 12 s : avec A, la sortie suit l'entrée ; avec E, elle reste bloquée à 0,96 s puis à 3,96 s, 5,96 s, 8,97 s : jusqu'au sous-titre suivant. Sur un vrai film, plusieurs minutes sans dialogue bloqueraient la lecture, et la mémoire. Le score `scene` vaut en plus min(différence, variation de la différence), et peut écarter deux changements de même ampleur à la suite. Ces variantes changent aussi les temps : le sous-titre y paraît à 1,00 s et disparaît à 4,00 s, quand la chaîne actuelle le montre une image (~0,04 s) plus tard des deux côtés (sub2video donne des temps qui reculent, « non monotonically increasing dts »).

**Le correctif (A) dans le serveur.** `cardBurnGraph` (`cardburn.go`, branche `claude/pgs-4k-carte`) : sur VA-API, `[sub]format=bgra,hwupload` sans `scale`, puis `overlay_vaapi=w=<largeur>:h='trunc(if(lt(overlay_iw/overlay_ih,1.6),<hauteur>,<largeur>*overlay_ih/overlay_iw)/2)*2'`, la même taille que donnait `scale`. Nvidia ne change pas (`overlay_cuda` ne met pas à l'échelle). L'essai de démarrage `overlayCardWorks` passe par la même mise à l'échelle (640×80 → 320×40) : un pilote qui ne sait pas la faire laisse le sous-titre au processeur. `TestBurnBench` du binaire de test de la session V2 (avant) et de la branche (après, linux/amd64, `CGO_ENABLED=0`, construit depuis un `git archive`), mêmes conditions, tour à tour, 3 passes après une passe à froid écartée :

| Film | Avant : 1er segment · 30 s prêtes · processeur | Après |
|---|---|---|
| Heart, 4K HEVC SDR → 1080p, PGS 2160p | 0,76 à 0,79 · 10,80 à 12,78 · 30,9 à 36,2 s | **0,54 à 0,55 · 5,82 à 5,84 · 5,5 à 5,6 s** |
| Les Parfaits, 1080p H.264, PGS 1080p | 0,29 · 3,68 à 4,08 · 3,5 à 3,6 s | 0,29 · 3,68 à 3,69 · 3,4 à 3,6 s |

- **Heart** : 30 s prêtes près de 2 fois plus vite, 6 fois moins de processeur, premier segment 0,2 s plus tôt. Sans sous-titres, la même chaîne est prête en ~4,9 s : il reste ~1 s et ~2,5 s de processeur au sous-titre.
- **Avant varie d'une série à l'autre** : 12,72 à 12,78 s et 35,6 à 36,2 s à 12:45, 10,80 à 11,00 s et 30,9 à 31,5 s à 13:00 (le chiffre du matin : 10,61 à 10,74 s, 30,5 à 30,9 s). Après, les trois passes tiennent dans 0,02 s.
- **Les Parfaits ne bouge pas** : son canevas a déjà la taille de l'image.
- **Justesse** : `TestBurnInOnTheCard` passe avant et après, avec un nouveau cas (canevas 3840×2160 sur un film 1920×800 réduit en 960×400 : la boîte tombe là où la met le canevas 1080p). `TestBurnInOfRealBitmapSubtitles` (processeur, VobSub compris) passe avant et après. `go vet` et `go test ./internal/transcoding/...` passent depuis un `git archive` propre (tour, Windows).
- **Fusionné dans main** (7096487a, par la session V2, sur un oui du propriétaire). Sur le portable, la RTX passe en premier et les tests passent. **Radeon avec le Mesa de Debian 12** (conteneur avec seulement `/dev/dri` et `mesa-va-drivers` 22.x) : l'essai `overlay_vaapi` échoue au démarrage, avec ou sans ce correctif, et la PGS reste sur le processeur. Sur l'Ubuntu du portable, Mesa plus récent, `overlay_vaapi` marche à la main. Une Radeon ne profite donc de la PGS sur la carte qu'avec un Mesa récent.
- **Radeon : quel Mesa incruste (2026-12-11).** Conditions : portable, Vega de la Ryzen (renoir, `/dev/dri/renderD128` seul passé au conteneur), noyau 7.0.0-44, `--cpus 4` ; l'essai de démarrage refait à la main (`h264.mkv` 1280×720 fait par libx264, `scale_vaapi` à 320×180, un cadre rouge à 50 % de 640×80 envoyé en bgra, `overlay_vaapi=w=320:h=40`, `h264_vaapi`, 5 images vers `null`), avec le FFmpeg du paquet 1.2.0 (sa propre libva 2.17) ou celui de l'image Docker 1.2.0. Le serveur du paquet 1.2.0 installé dans un Debian 12 dit lui-même `overlay_card: false`.

  | Mesa (radeonsi) | Où | `overlay_vaapi` |
  |---|---|---|
  | 22.3.6 | Debian 12 | refusé : « VAAPI driver doesn't support overlay » |
  | 25.0.7 | Debian 12 backports, Debian 13, **notre image Docker 1.2.0** | refusé, même message |
  | 26.1.6 | Debian 13 backports (dans l'image 1.2.0) | refusé, même message |
  | 26.2.4 | Ubuntu 26.04 (l'hôte du portable) | **passe** |

  Le pilote ne déclare le mélange de deux images qu'à partir d'un Mesa 26.2, quelque part après 26.1.6. Le serveur fait ce qu'il faut : l'essai de démarrage échoue et la PGS reste sur le processeur, sans erreur. Mais sur une Radeon, **notre image Docker n'a jamais la PGS sur la carte**, et un paquet sur Debian 12 ou 13 non plus. Le décodage, les tons et l'encodage sur la carte ne changent pas.
- **Reste à vérifier** : `overlay_vaapi` qui met à l'échelle sur d'autres puces Intel (si le pilote refuse, l'essai de démarrage renvoie au processeur, sans les gains) ; un vrai film à PGS 2160p avec beaucoup de dialogues ; l'image regardée à l'œil (seuls le PSNR et les tests de place l'ont vérifiée).

### ASS stylés incrustés par libass

Le propriétaire a choisi de remettre libass dans notre FFmpeg (2026-12-10). Une piste ASS/SSA du fichier qui vient avec ses polices (fichiers joints `ttf`/`otf`) est dessinée dans l'image par le filtre `ass`, avec ses positions, ses styles et ses effets. Sans polices jointes, ou sans libass, elle reste servie en WebVTT, styles perdus. Le script et les polices sont extraits une fois, en une lecture du fichier, et gardés dans le cache des sous-titres (`SubtitleCache.Styled`). Les polices y prennent des noms fixes : ceux du fichier viennent de son auteur (chemins, « .. »). Ils sont copiés dans le dossier de la conversion, où le filtre les lit par des noms relatifs. Après un saut, les temps sont décalés autour du filtre (`setpts`). libass dessine en mémoire : jamais sur la carte.

Conditions : le même portable, notre FFmpeg avec libass (`out-ass`), 3 passes.

| Mesure | Résultat |
|---|---|
| Bundle amd64 | 121 091 333 → 126 302 943 octets (**+5,2 Mo**), binaire `ffmpeg` +9 ko |
| Bibliothèques ajoutées | libass 9, FreeType 6, FriBidi 0, HarfBuzz 0, Fontconfig 1, puis par eux glib 2.0, pcre2-8, graphite2, brotli (common, dec) et libpng16 : 11 fichiers, de Debian 12, inscrits dans `BUNDLED.txt` |
| Coût sur 30 s de Parfaits, NVENC `p4` | 1,70 à 1,72 s sans sous-titres ; **3,92 à 4,00 s** avec un script chargé (deux lignes floutées et un panneau tourné qui bouge à chaque image) : encore 7,6 fois le temps réel. Processeur 9,4 → 10,6 s |
| Justesse | `TestBurnInStyled` : une boîte dessinée par le script apparaît et disparaît à ses temps, depuis le début et après un saut à 18 s ; la police jointe sous le nom `../../evil.ttf` est écrite sous le nom du cache, nulle part ailleurs |

- **Pourquoi Fontconfig.** La libass de Debian 12 est liée à Fontconfig, et HarfBuzz à glib. S'en passer voudrait dire construire libass nous-mêmes, comme dav1d. Ce qu'il apporte : les polices du système en repli, quand un style nomme une police que le fichier n'a pas jointe (« Arial »).
- **Comment les polices sont trouvées.** Essai dans un conteneur Debian 12 nu, sans aucune police ni configuration : un script qui nomme la police jointe s'affiche (1361 points allumés). Un script qui nomme une police absente n'affiche rien, même avec une autre police dans `fontsdir` (« failed to find any fallback »). Avec `fontconfig-config` (dont dépend le paquet `.deb`, et qui tire `fonts-dejavu-core`), le repli marche. L'image Docker a déjà les deux. Les sorties « typesettées » joignent les polices qu'elles nomment : c'est le cas visé.
- **Repli sur les polices du film (2026-12-10, après le N100).** Le banc N100 de l'étude FFmpeg a montré le cas réel : sans `/etc/fonts` ni polices, une ligne qui nomme une police absente n'affiche rien, pas même un dessin `\p1` (0 point allumé). C'est aussi le cas de l'archive Linux, d'une image allégée et de Windows. Correction côté serveur, sans toucher à `engine/ffmpeg` (même clé de cache) : chaque conversion qui incruste un ASS écrit un `fonts.conf` dans son dossier, qui inclut `/etc/fonts/fonts.conf` s'il existe (sous Windows, `%SystemRoot%\Fonts`), ajoute le dossier `fonts` des polices jointes au film et met le cache de Fontconfig dans le dossier. FFmpeg le reçoit par `FONTCONFIG_FILE`. Le repli est alors une police du système s'il y en a, sinon une police du film, jamais rien. Essai : `TestBurnInStyled` (style « Sans », non joint, police jointe DejaVu Sans) dans un conteneur Debian 12 avec seulement les bibliothèques du `.deb`, sans `fontconfig-config` ni polices, bundle amd64 de main : réussi (21,9 s). Le test joignait jusqu'ici un faux fichier de police, il ne pouvait donc pas réussir sans polices système ; il joint maintenant une vraie police (`PROTOFLIX_TEST_FONT`, sinon celle du système, sinon il saute).
- **`watch.sh`** suit les nouvelles bibliothèques sans changement : il lit les paquets de `BUNDLED.txt` (`libass9:amd64 1:0.17.1-1+deb12u1`, etc.) et les compare au candidat d'apt.
- **Clé du cache.** `deploy/package/ffmpeg.sh` triait les fichiers de `engine/ffmpeg` avec `sort`, qui suit la locale : le même arbre donnait 5ed86635d768a42a sur le portable (fr_FR) et 1c2432282ea8e989 sous Git Bash. Trié en `LC_ALL=C` depuis 9be4b76b : **1c2432282ea8e989** partout, et les deux tars ci-dessous sont rangés sous cette clé (portable : `~/pf-ffcache/`, tour : `dist/.ffmpeg-cache/`). Les deux tars de l'arbre de main (fdd0fcfc), clé 5ed86635d768a42a avant le tri corrigé, 1c2432282ea8e989 après, construits sur le portable le 2026-12-10 : amd64 126 302 943 octets (le même que l'essai), arm64 **46 667 293 octets**, contre 40 652 739 pour le bundle arm64 d'avant libass que le Pixel utilise (**+6,0 Mo**, 7 → 18 bibliothèques, les mêmes 11 qu'en amd64). Le bundle arm64 essayé sur le Pixel 6 (dossier temporaire, pas déployé) : `ass` et `subtitles` présents, et le script chargé s'y dessine comme sur le portable (lignes accentuées, panneau tourné, police jointe). Windows : la construction attend un moment convenu avec le propriétaire (elle charge la tour).


### N100 : HEVC 12 bits et 4:2:2 sur la puce (2026-12-10)

Les films HEVC Main 12 (`yuv420p12le`) et Main 4:2:2 10 (`yuv422p10le`) partaient au décodage sur le processeur : `hw.Decodes` (`vaapi.go`) n'acceptait que « main » et « main 10 ». ffprobe nomme les deux profils « Rext » (pas « Main 12 ») ; l'analyse de la bibliothèque garde ce profil tel quel, le `pix_fmt`, et 12 ou 10 bits. Ils sont désormais reconnus par leurs pixels, et acceptés seulement si chaque chaîne que l'autotest a trouvée sur la carte les prend (échantillons 640×360 faits par libx265 en HDR10, car l'encodeur de la puce n'en fait pas). Capacités `decode_hevc12` et `decode_hevc422`. Branche `claude/vaapi-hevc-rext`, commit 829159b7.

Conditions : Intel N100 (Alder Lake-N, iHD), notre FFmpeg 9.1 (`~/v3/ffnew`), binaire de test linux/amd64 (CGO_ENABLED=0), machine au repos (charge 0,02, aucun banc en cours), serveur de test non touché.

- Décodage seul sur la puce, échantillons 4K de libx265 : environ 185 im/s pour l'un et l'autre (mesure du matin).
- Chaînes essayées à la main sur 12 bits, 4:2:2 10 et, pour comparer, 10 bits (640×360, HDR10) : 8 bits pour l'encodeur, HDR gardé (HEVC Main 10, PQ conservé), tons Vulkan entre décodeur et encodeur VAAPI avec et sans copie, mise à l'échelle avant les tons du processeur, `tonemap_vaapi` (avec ou sans passage en p010), `deinterlace_vaapi`, hybride (décodage processeur puis `hwupload`) : toutes passent, comme en 10 bits. Image des tons Vulkan : luma moyenne 116,5 (12 bits) et 116,9 (4:2:2) contre 116,8 (10 bits). `overlay_vaapi` manque à cette compilation (OverlayCard faux ici) ; la chaîne tout Vulkan (`hwaccel vulkan`) échoue déjà en 10 bits sur cette puce : ni l'une ni l'autre ne sont donc vérifiées sur ces formats.
- Détection du serveur (`Engine.Hardware`) : les deux capacités apparaissent ; la détection passe de 1,0 à 1,3 s (deux passes chacune, alternées).
- Bout en bout par le Manager, 4K 48 images vers 1080p à 20 Mb/s (h264_qsv derrière la chaîne VAAPI, comme le serveur sur cette puce), comparé au même film décodé et converti par le processeur (zscale, `tonemap_protoflix`, h264_vaapi) :

| Source | Chaîne sur la puce | Images | PSNR Y / U / V (dB) | Luma moyenne puce / processeur |
|---|---|---|---|---|
| Main 12 HDR10 (PQ, 1000 nits) | tons Vulkan-VAAPI direct | 48/48 | 40,8 / 43,5 / 35,5 | 118,5 / 118,7 |
| Main 12 SDR | `scale_vaapi` nv12 | 48/48 | 43,0 / 44,0 / 40,2 | 126,3 / 126,3 |
| Main 4:2:2 10 SDR | `scale_vaapi` nv12 | 48/48 | 44,4 / 41,8 / 37,7 | 126,3 / 126,3 |

Le PSNR compare deux sorties encodées (pas une référence sans perte) : il inclut les pertes des deux encodeurs. Reste à vérifier sur d'autres puces Intel (UHD 750 : `tonemap_vaapi` sur p012) et AMD (Mesa ne décode pas toujours le 12 bits ni le 4:2:2 : l'autotest l'écartera alors), sur un vrai film, et avec un FFmpeg qui a `overlay_vaapi`.

### N100 : HEVC 12 bits et 4:2:2 avec un vrai film, sous-titres PGS sur la puce et libass (2026-12-10)

Conditions communes : Intel N100 (Alder Lake-N, Ubuntu 26.04, noyau 7.0.0-44, i915), VA-API 1.24.0, le pilote iHD du bundle (intel-media-driver 26.3.5, `va_drivers=protoflix`). Notre FFmpeg 9.1 du bundle amd64 de la session V2 (`rel/out-amd64`, avec libass et les trois filtres d'overlay, clé de cache 1c2432282ea8e989), et pour « avant » le même sans les overlays (`out-base`). Machine au repos : charge 0,0 à 0,4 au départ, aucun autre banc (celui des modes d'énergie terminé avant), processeur à 40-44 °C au départ, 60-64 °C à la fin. Bundle lancé avec `LD_LIBRARY_PATH=<bundle>/lib` ; `ldd` résout tout, même sans (RUNPATH) ; pris au système : libc, libm, libz, libssl3, libcrypto3, libdrm, libstdc++, libgcc_s, libzstd et libexpat (pour Fontconfig).

**HEVC Main 12 et Main 4:2:2 10, vrai film.** Un extrait de 30 s d'Interstellar 4K HDR10 (HEVC Main 10, 3840×2160, PQ, 4000 nits, MaxCLL 1242) et un de Heart 4K SDR (HEVC Main, 3840×1600), pris à 600 s par copie de flux. Réencodés sur la tour Windows par le FFmpeg 9.0.2 de winget (libx265, `-preset medium -crf 18`, `-threads 4` et `pools=4`, 5 à 6,5 min par extrait) en `yuv420p12le` et `yuv422p10le`, les métadonnées HDR10 de la source reprises (`master-display`, `max-cll`). ffprobe : `Rext` pour les quatre. x265 écarte `hdr10-opt` hors du 10 bits 4:2:0 (sans effet sur le flux). Extraits de 782 images (32,6 s) pour Interstellar, 752 (31,4 s) pour Heart.

- **Détection du serveur** : le vrai binaire de la branche (829159b7, linux/amd64, CGO_ENABLED=0), dossier de données neuf, 127.0.0.1:8297, arrêté après la détection. « chain found » : `decode_hevc12` et `decode_hevc422` y sont, avec `overlay_card=true`. Cette fois l'essai Rext passe aussi par `overlay_vaapi` (`rextPasses`), ce que la mesure précédente n'avait pas pu vérifier.
- **Conversions** : celles que le serveur choisit (`playback.Decide` puis `Args`, comme `TestBanc`), 1080p, binaire de test temporaire non commité. « Puce » : la détection telle quelle. « Processeur » : la même détection sans décodage sur la puce, c'est-à-dire ce que faisait le serveur avant la branche. 3 passes chacune, toutes gardées (écart < 3 %).
  - HDR10 sur la puce : `scale_vaapi` p010, tons `tonemap_protoflix_vulkan` (Vulkan-VAAPI direct), `h264_qsv`. SDR : `scale_vaapi` nv12, `h264_qsv`.
  - Processeur : `-skip_loop_filter noref`, `zscale` bicubique, `tonemap_protoflix` (HDR), `hwupload`, `h264_vaapi`. Même débit des deux côtés (4,4 à 4,5 Mb/s en HDR, 10 à 11 Mb/s en SDR).

| Source | Puce : temps · temps réel · processeur | Processeur : temps · temps réel · processeur | Images | PSNR Y / U / V (dB) · SSIM Y | Luma moyenne puce / processeur |
|---|---|---|---|---|---|
| Main 12 HDR10 | **5,91 à 5,95 s · 5,5× · 4,5 à 4,6 s** | 18,8 à 19,2 s · 1,7× · 69,4 à 69,6 s | 782/782 | 40,4 / 51,2 / 50,2 · 0,986 | 76,1 / 76,1 |
| Main 12 SDR | **3,93 à 4,11 s · 7,7 à 8,0× · 3,2 à 3,6 s** | 16,0 s · 2,0× · 55,2 à 55,3 s | 752/752 | 41,7 / 49,4 / 49,7 · 0,979 | 72,5 / 72,5 |
| Main 4:2:2 10 HDR10 | **6,68 à 6,69 s · 4,9× · 4,4 à 4,5 s** | 18,2 à 18,5 s · 1,8× · 66,1 à 66,2 s | 782/782 | 41,2 / 51,5 / 50,7 · 0,987 | 76,1 / 76,1 |
| Main 4:2:2 10 SDR | **4,68 à 4,76 s · 6,6 à 6,7× · 3,5 s** | 13,1 à 13,3 s · 2,4× · 47,5 à 47,7 s | 752/752 | 42,7 / 49,4 / 49,7 · 0,982 | 72,6 / 72,5 |
| Main 10 HDR10 (l'extrait d'origine, pour comparer) | 5,90 à 5,96 s · 5,5× · 4,5 s | 14,8 à 15,1 s · 2,2× · 52,3 à 52,5 s | 782/782 | 40,0 / 49,1 / 48,0 · 0,984 | 76,2 / 76,1 |

- **Le gain** : sur la puce, le 12 bits HDR10 va aussi vite que le Main 10 du même film (5,5×). Il demande 15 fois moins de processeur qu'avant (4,6 s contre 69,5 s pour 32,6 s de film) et va 3,2 fois plus vite. Le 4:2:2 HDR10 est un peu plus lent (4,9×) mais demande autant de processeur. Avant, au décodage par le processeur, un seul spectateur prenait plus de deux cœurs du N100 sur quatre.
- **Justesse** : toutes les images sont là. La luma moyenne est la même à 0,1 près. Le PSNR et le SSIM sont du même ordre que pour le Main 10, que la puce décodait déjà (40,0 dB). Ils comparent deux sorties encodées par deux encodeurs différents (QSV et VAAPI), le processeur sautant en plus le filtre de boucle des images non référencées : ce n'est pas une référence sans perte. Image vérifiée à l'œil à 15 s (12 bits HDR10, puce et processeur ; 4:2:2 HDR10, puce) : tons justes, rien de décalé.
- **Pas de défaut trouvé dans la branche** : rien à corriger.

**Sous-titres PGS dessinés par la puce (`overlay_vaapi`), première mesure sur Intel.** Au démarrage, l'essai choisit VA-API (`overlay_card=true`) : **iHD accepte le PGS envoyé en `format=bgra,hwupload`** et `overlay_vaapi` le pose, sans erreur. `TestBurnInOnTheCard` passe (même taille, après un saut à 18 s, canevas 1080p sur un film recadré et réduit, canevas SD étiré). `TestBurnInOfRealBitmapSubtitles` (chemin du processeur, VobSub compris) passe aussi.

`TestBurnBench` sur les clips de la session V2 (30 s, piste PGS fabriquée au format du disque, 1080p à 12 Mb/s, décodage sur la puce). 3 passes après une passe à froid écartée :

| Film | Avant (`out-base`) : 1er segment · 30 s prêtes · processeur | Après (`overlay_vaapi`) |
|---|---|---|
| Heart, 4K HEVC SDR → 1080p, PGS 2160p | 0,67 à 0,68 · 12,49 à 12,72 · 36,5 à 37,1 s | 0,75 à 0,77 · **10,61 à 10,74 · 30,5 à 30,9 s** |
| Les Parfaits, 1080p H.264, PGS 1080p | 0,51 à 0,54 · 10,36 à 10,50 · 28,1 à 29,0 s | **0,29 · 3,66 à 3,69 · 3,5 s** |

- **Les Parfaits** : 30 s prêtes 2,8 fois plus vite, 8 fois moins de processeur, premier segment en 0,29 s.
- **Heart gagne peu** (−16 % de temps, −17 % de processeur), et son premier segment perd 0,08 s. Il reste 30 s de processeur pour 30 s de film. À vérifier : le canevas PGS en 3840×2160 est sans doute mis à l'échelle par le processeur (bicubique, bgra) à chaque image, avant `hwupload`. Sur la RTX 3050 du portable, le même film tombait à 11,3 s de processeur.

**libass.** Les Parfaits, 30 s, `scale=1920:800`, puis `format=nv12,hwupload` et `h264_vaapi` à 12 Mb/s, décodage par le processeur. Avec ou sans `ass=f=heavy.ass:fontsdir=fonts` (le script chargé de la session V2 : deux lignes floutées, accentuées, et un panneau tourné qui bouge à chaque image, police DejaVu Sans jointe). 3 passes après une passe à froid écartée :

| Mesure | Sans | Avec le script |
|---|---|---|
| Temps · temps réel | 3,65 à 3,66 s · 8,2× | **7,60 à 7,69 s · 3,9×** |
| Processeur (utilisateur + système) | 10,8 à 10,9 s | **15,2 à 15,3 s** |

- **Le N100 n'a ni Fontconfig configuré, ni police** : pas de `/etc/fonts`, pas de `/usr/share/fonts`, seul `fonts-ubuntu-console`. Chaque lancement écrit quatre fois « Fontconfig error: Cannot load default config file », sans effet.
- **La police jointe est bien dessinée** : à 1 s, 11 189 points de luma ≥ 225 contre 1 677 sans le filtre. L'image a été regardée : les deux lignes accentuées et le panneau orange tourné y sont.
- **`TestBurnInStyled` échoue ici**, et c'est la machine, pas le code. Son script nomme « Sans », que le fichier ne joint pas (la police jointe est un faux fichier). Sans configuration Fontconfig, libass ne trouve aucun repli (« fontselect: failed to find any fallback ») et ne dessine alors rien de l'événement, pas même le rectangle tracé en `\p1`. Vérifié à la main avec le même rectangle 200×40 : 0 point sans police, 0 avec DejaVu dans `fontsdir` (la police nommée reste « Sans »), 8 000 avec un `FONTCONFIG_FILE` qui liste le dossier de DejaVu. C'est le constat du conteneur Debian nu (plus haut), confirmé sur un vrai serveur.
- **Revérifié après le correctif 71e7d045 (12:20, même N100, toujours sans `/etc/fonts`).** `burn-fc.test` (bundle amd64 clé 1c2432282ea8e989, `PROTOFLIX_TEST_FONT` = DejaVu Sans) : `TestBurnInStyled` réussit, 2 sous-tests sur 2 (3,1 s). Le repli sur la police du film marche sur une vraie machine sans polices.
- Conséquence pour une installation sans le paquet `.deb` (archive, ou machine sans `fontconfig-config`) : un script qui nomme une police non jointe ne s'affiche pas du tout. Une piste : livrer avec le bundle un `fonts.conf` minimal et une police de repli, et poser `FONTCONFIG_FILE` pour FFmpeg.

Reste à vérifier : ~~d'où vient le processeur de Heart avec `overlay_vaapi` (canevas 2160p)~~ (trouvé et corrigé, « PGS dessinés sur la carte ») ; `overlay_vaapi` sur d'autres puces Intel et sur AMD ; libass avec la chaîne complète du serveur (`TestBurnInStyled` sur une machine qui a des polices), le repli des polices sur Windows.

### N100 : combien de spectateurs, Jellyfin face à ProtoFlix (2026-12-10)

**Conditions.** N100 du collègue (Ubuntu 26.04, 4 cœurs, 11 Go, iHD), au repos, 13:19-13:46 UTC.
- **ProtoFlix :** serveur de `main` 151d5f12, construit sous Windows (`GOOS=linux`, `CGO_ENABLED=0`), avec le FFmpeg V2 du portable (`/opt/pf/formats-v2/rel/out-amd64/ffmpeg` : FFmpeg 9.1 de `main` et ses filtres, iHD 26.3.5, libvpl 2.17). L'ancien `~/cmp/ff-aac2` n'existe plus.
- **Sa commande, relevée dans `/proc` pendant une lecture** (`pfcap.py`, client web H.264 8 bits 1080p) :
  - HDR10 : `scale_vaapi` en P010, `tonemap_protoflix_vulkan=peak=…:dynamic=1:vaapi_out=1`, puis `h264_qsv` basse consommation, `-async_depth 2` ;
  - SDR : `scale_vaapi` en NV12, puis `h264_qsv` ;
  - débits : 5,43 Mb/s (Interstellar), 3,50 Mb/s (Forrest, son copié), 12 Mb/s (Heart).
- **Jellyfin 12.4 :** en QSV avec son FFmpeg et son pilote, sa commande telle que son journal la montre (identique à `~/cmp/jf-*.cmd`, revérifiée aujourd'hui) :
  - `h264_qsv -low_power 1 -preset veryfast` ;
  - tons par `procamp_vaapi=b=16,tonemap_vaapi` ;
  - 8,8 Mb/s (Interstellar), 8,4 Mb/s (Forrest), 11,4 Mb/s (Heart) ;
  - son `libfdk_aac` 5.1 à 640 kb/s.
- **Données :** copies de `~/cmp/pf-data` (migrée de la version 51 à 67) et de `~/cmp/jf-data` (port 8297, 127.0.0.1 seulement), dans `~/cmp/jfvs`.

**Le plafond des commandes** (`multi_jfvs.py`, d'après `bench/multi_n100.py`). n copies lancées ensemble sur les 30 premières secondes du même film. On part de 6 pour ProtoFlix et de 4 pour Jellyfin, puis on monte ou on descend jusqu'à encadrer le seuil. Entre deux paliers, 5 s de pause, puis on attend que le boîtier repasse sous 50 °C (30 s au plus).

Relevés : vitesse de la plus lente · processeur de toutes · mémoire prise au système (`MemAvailable`) · boîtier (`coretemp`) au départ → au pic · fréquence moyenne des cœurs · temps du moteur vidéo (`drm-engine-video`).

| Film, n | ProtoFlix | Jellyfin |
|---|---|---|
| Heart 4K SDR, 4 | | 2,02× · 26,7 s · 1 570 Mo · 41 → 45 °C · 995 MHz |
| Heart, 6 | 1,39× · 41,7 s · 1 247 Mo · 38 → 44 °C | 1,38× · 37,9 s · 2 324 Mo |
| Heart, 7 | 1,19× · 47,5 s · 1 458 Mo | 1,19× · 47,6 s · 2 731 Mo |
| **Heart, 8** | **1,043×** · 56,9 s · 1 629 Mo · 39 → 47 °C · 1 235 MHz · moteur 28,1 s | **1,037×** · 50,6 s · 3 096 Mo · 43 → 48 °C · 995 MHz · 28,1 s |
| Heart, 9 | 0,928× · 65,8 s · 1 892 Mo | 0,923× · 63,0 s · 3 511 Mo |
| Interstellar 4K HDR10, 4 | | 1,31× · 38,6 s · 3 476 Mo · 46 → 63 °C |
| **Interstellar, 5** | **1,132×** · 47,6 s · 2 117 Mo · 45 → 60 °C · 1 231 MHz · moteur 25,9 s | **1,078×** · 47,4 s · 4 363 Mo · 45 → 53 °C · 1 010 MHz · 27,0 s |
| Interstellar, 6 | 0,948× · 56,1 s · 2 474 Mo | 0,900× · 57,1 s · 5 208 Mo |

| Spectateurs tenus à 1,0× ou plus | ProtoFlix | Jellyfin |
|---|---|---|
| Heart 4K SDR | **8** | **8** |
| Interstellar 4K HDR10 | **5** | **5** |

- **Rien de neuf par rapport au 2026-11-29** (« N100 : combien de spectateurs à la fois ») : mêmes plafonds, mêmes vitesses à 0,01× près. Le moteur vidéo de la carte est plein dans les deux cas (97-98 % de la durée), c'est lui la limite.
- **Jellyfin prend environ deux fois plus de mémoire** : 3,1 contre 1,6 Go à 8 Heart, 4,4 contre 2,1 Go à 5 Interstellar.
- **Sur Interstellar, ProtoFlix garde 5 % de marge** de plus (1,13× contre 1,08×) avec un débit plus bas (5,4 contre 8,8 Mb/s). À 6, les deux passent sous le temps réel.
- Forrest n'a pas été refait ici : 7 contre 7 le 2026-11-29.

#### Fidélité HDR remesurée (2026-12-10)

Méthode de `~/cmp/qref.sh` (2026-11-28) : les 30 premières secondes que chaque serveur envoie réellement, enregistrées par l'API (`qsave.py` : session ProtoFlix `web-chromium@1` en 1080p ; Jellyfin avec un profil H.264 8 bits 1080p à 12 Mb/s au plus). Chaque enregistrement est comparé à la référence de `~/cmp/refs`, réduite au lanczos à sa taille, en PSNR Y et SSIM Y (`qcmp.sh`). Les références du 28-11 sont réutilisées : elles sont faites après les extraits (`banc-films`, 19:39) et à la même taille de sortie. Pour le HDR, c'est `libplacebo` (hable, `contrast_recovery=0`, `gamut_mode=clip`, FFmpeg de Jellyfin) ; pour le SDR, la source réduite au lanczos.

| Film | ProtoFlix, 28-11 (d87d812c) | **ProtoFlix, 10-12 (151d5f12)** | Jellyfin QSV, 28-11 | Jellyfin QSV, 10-12 |
|---|---|---|---|---|
| Forrest 4K HDR10 | 37,4 dB · 0,973 · 4,0 Mb/s | **38,5 dB · 0,974 · 4,0 Mb/s** | 26,2 dB · 0,894 · 9,1 Mb/s | 26,2 dB · 0,894 · 9,1 Mb/s |
| Interstellar 4K HDR10 | 34,3 dB · 0,980 · 5,9 Mb/s | **37,7 dB · 0,982 · 6,2 Mb/s** | 31,0 dB · 0,976 · 9,9 Mb/s | 31,0 dB · 0,976 · 9,9 Mb/s |
| Heart 4K SDR | 40,5 dB · 0,977 · 12,8 Mb/s | 40,5 dB · 0,977 · 13,0 Mb/s | 40,5 dB · 0,976 · 12,7 Mb/s | 40,5 dB · 0,976 · 12,7 Mb/s |

Débits : ceux du flux servi, son compris. Chez nous, le son est copié sur Forrest et en AAC 5.1 à 640 kb/s sur les deux autres.

- **Le passage des tons dans l'unité de libplacebo (30-11) rapproche notre image de la référence :** +1,1 dB sur Forrest, **+3,4 dB sur Interstellar**, au même débit vidéo.
- **Jellyfin n'a pas bougé** au dB près. Son `tonemap_vaapi` reste loin de la référence sur Forrest (26,2 dB), avec 2,3 fois notre débit.
- Heart (SDR, sans tons) : égalité, comme le 28-11.
- **Limite de la mesure :** la référence est une courbe (hable de libplacebo), pas un œil. Un écart de dB dit « plus proche de cette courbe », pas « plus beau ». Pour Jellyfin, la même commande donne les mêmes débits à 1 kb/s près les 28-11 et 10-12 (9 134 → 9 133, 9 903 et 12 672 kb/s).

#### Jellyfin en vrai serveur : 8 spectateurs (2026-12-10, 13:34)

Jellyfin 12.4 en service utilisateur sur 127.0.0.1:8297, données copiées, réglages d'origine du banc : QSV, basse consommation, tons VPP, sans limitation de vitesse (`EnableThrottling` à false dans `encoding.xml`).
- **Les films :** Forrest, Interstellar et Heart refaits 5 fois bout à bout sans réencoder (`-stream_loop 4 -c copy`, 10 min 8 s), chacun dans son dossier : posés dans un seul dossier, Jellyfin en faisait un seul film à trois versions.
- **Le client, `jfspect.py`** (modelé sur `spect.py`) :
  - un appareil (`DeviceId`) par spectateur, sur le compte de banc ;
  - `PlaybackInfo` avec un profil qui impose H.264 8 bits en 1920×1080 au plus, puis l'URL `master.m3u8` de Jellyfin ;
  - la lecture part quand 10 s sont chargées, à 1×, avec 30 s chargées d'avance au plus ;
  - `/Sessions/Playing/Progress` toutes les 10 s ;
  - une attente est comptée quand la seconde suivante manque.
- **Le déroulé :** 8 spectateurs, un toutes les 30 s (Forrest, Interstellar, Heart, en alternance), 8 min chacun. `mon.py` relève la machine toutes les 2 s.

| Spectateur (arrivée) | Film | Premier segment | Départ de la lecture | Attentes | Attente totale (la plus longue) | Requête de segment, médiane · max |
|---|---|---|---|---|---|---|
| 1 (0 s) | Forrest | 1,75 s | 3,0 s | **0** | 0 | 0,04 · 1,2 s |
| 2 (30 s) | Interstellar | 2,61 s | 5,5 s | **0** | 0 | 0,04 · 2,5 s |
| 3 (60 s) | Heart | 3,24 s | 7,3 s | **0** | 0 | 0,04 · 2,9 s |
| 4 (90 s) | Forrest | 3,76 s | 9,0 s | **0** | 0 | 2,55 · 3,7 s |
| 5 (120 s) | Interstellar | 5,18 s | 12,0 s | 39 | **11,2 s** (0,4 s) | 3,08 · 5,1 s |
| 6 (150 s) | Heart | 5,70 s | 13,6 s | 59 | **20,8 s** (0,7 s) | 3,16 · 5,6 s |
| 7 (180 s) | Forrest | 5,88 s | 14,6 s | 65 | **25,0 s** (0,8 s) | 3,15 · 5,8 s |
| 8 (210 s) | Interstellar | 7,92 s | 18,8 s | 59 | **21,1 s** (0,8 s) | 3,05 · 7,8 s |

La machine pendant ce temps :
- moteur vidéo occupé à 99 % dès le premier spectateur ;
- 8 FFmpeg au plus, processeur à 1,58 cœur en moyenne (1,89 au plus) ;
- 6,2 Go de mémoire pris (MemAvailable de 9,96 à 3,74 Go) ;
- dossier des conversions jusqu'à 3,9 Go, 5,2 Go écrits ;
- boîtier 43 → 68 °C.

- **Jellyfin sert 4 spectateurs sans attente, pas plus.** Ce sont les quatre premiers : sans limite de vitesse, chaque conversion part à pleine vitesse et prend de l'avance tant que la carte a de la place. Les 4 derniers reçoivent leurs segments un peu moins vite que le temps réel : 39 à 65 arrêts courts (0,4 à 0,8 s au plus), 11 à 25 s d'arrêt en 8 min. Pour le spectateur, c'est une lecture qui hoquette toutes les 7 à 12 s. Jellyfin n'en refuse aucun.
- **Face à ProtoFlix** (équilibré, 12 spectateurs aux mêmes arrivées et mêmes films, « N100 : le banc par film, les trois modes et le budget d'éco ») :
  - ProtoFlix : 6 servis à 0,1 s d'attente en tout, les suivants refusés net (503) ; éco : 5 servis sans aucune attente ;
  - Jellyfin : 4 sans attente, 4 qui hoquettent ;
  - avec les deux mêmes modes, l'idée du propriétaire (« au moins 4 ») est juste pour Jellyfin, et ProtoFlix sert 5 à 6 spectateurs propres.
- **Pas tout à fait le même client.** Le banc ProtoFlix (`spect.py`) jouait dès le premier segment, celui-ci attend 10 s chargées. ProtoFlix n'a pas été repassé avec `jfspect.py`, faute de temps sur la machine. Fait le lendemain, ci-dessous.

#### ProtoFlix avec le même client : 6 spectateurs sans arrêt (2026-12-11, 13:55-14:10)

`pfspect.py` reprend les règles de lecture de `jfspect.py` sur l'API de ProtoFlix :
- la lecture part à 10 s chargées, à 1×, avec 30 s d'avance au plus ;
- un arrêt est compté quand la seconde suivante manque ;
- la liste de lecture de ProtoFlix grandit pendant la conversion (EVENT) : elle est relue jusqu'à sa fin.

Conditions :
- **Le déroulé et les films :** le même que pour Jellyfin. 8 spectateurs, un toutes les 30 s (Forrest, Interstellar, Heart en alternance), 8 min chacun ; les trois films refaits 5 fois bout à bout sans réencoder (10 min 8 s).
- **Le serveur :** jetable, construit depuis `main` d354b3e9, avec la FFmpeg de la 1.2.0 (identique à la construction du portable, vérifié le matin). Mode équilibré, réglage d'origine.
- **Les comptes :** un administrateur de test créé par `/api/v1/setup` et 3 comptes invités, deux conversions par compte, un appareil par spectateur.
- **Le relevé :** `mon.py` toutes les 2 s. N100 au repos au départ (charge 0,0).

| Spectateur (arrivée) | Film | Premier segment | Départ de la lecture | Arrêts |
|---|---|---|---|---|
| 1 (0 s) | Forrest | 0,41 s | 1,7 s | **0** |
| 2 (30 s) | Interstellar | 0,44 s | 2,1 s | **0** |
| 3 (60 s) | Heart | 0,44 s | 2,6 s | **0** |
| 4 (90 s) | Forrest | 0,40 s | 1,9 s | **0** |
| 5 (120 s) | Interstellar | 0,87 s | 5,9 s | **0** |
| 6 (150 s) | Heart | 0,68 s | 5,1 s | **0** |
| 7 (180 s) | Forrest | refusé (503 `resources_exhausted`, en 0,03 s) | | |
| 8 (210 s) | Interstellar | refusé (503, en 0,01 s) | | |

Chaque requête de segment a pris 0,01-0,02 s au plus : chaque conversion restait devant la lecture.

La machine pendant ce temps :
- 6 FFmpeg au plus, moteur vidéo à 99 % au plus ;
- processeur à 1,23 cœur en moyenne (1,99 au plus), contre 1,58 (1,89) pour Jellyfin ;
- 2,0 Go de mémoire pris (MemAvailable de 9,65 à 7,68 Go), contre 6,2 Go ;
- dossier des conversions jusqu'à 2,4 Go, contre 3,9 Go ;
- boîtier 40 → 60 °C, contre 43 → 68 °C.

**Avec le même client, ProtoFlix sert 6 spectateurs sans un arrêt et refuse net les 2 suivants. Jellyfin en sert 4 sans arrêt, et laisse hoqueter les 4 suivants** (39 à 65 arrêts, 11 à 25 s d'arrêt en 8 min). Le premier segment arrive 4 à 12 fois plus tôt chez nous (0,40-0,87 s contre 1,75-7,92 s). Fichiers : `spect-pf8.jsonl`, `mon-pf8.jsonl`, `pfspect.py`, journal du serveur, dans `~/cmp/usages/logs` sur le N100.
- 6 des 8 journaux FFmpeg de Jellyfin ont été gardés (les deux derniers manquaient à la copie). Ils montrent la commande attendue, `-b:v 8776457` et `tonemap_vaapi` pour Interstellar, 1,24× en fin de conversion.

Fichiers : `~/cmp/jfvs/logs` sur le N100 (scripts, `multi.jsonl`, commandes relevées, `qcmp.txt`, `spect-jf8.jsonl`, `mon-jf8.jsonl`, journaux des deux serveurs, journaux FFmpeg de Jellyfin), copiés sur la tour dans le dossier temporaire de la session (`n100-jellyfin`). Le reste de `~/cmp/jfvs` (serveurs, FFmpeg, copies de données, films longs, enregistrements de 30 s) est effacé, et Jellyfin est arrêté. `~/cmp` n'a pas été touché.

#### Autres usages sur le N100 : AV1, Dolby Vision 5, sous-titres incrustés, TV en direct (2026-12-10, 14:28-14:53)

**Conditions.** Même N100, au repos (charge 0,0 à 0,4 au départ, aucun autre banc), 14:15-14:59 UTC en tout.
- **ProtoFlix :** serveur de `main` f58a535f (avec 7096487a, 657df51e et 63d4f65d), construit sous Windows (`GOOS=linux`, `CGO_ENABLED=0`). FFmpeg : le bundle amd64 de la session V2 (`/opt/pf/formats-v2/rel/out-amd64` du portable, celui de midi, avec libass et les overlays), iHD 26.3.5 du bundle. Chaîne trouvée au démarrage : `decode_av1`, `card_tones_dovi`, `overlay_card=true`, `styled_subtitles=true`.
- **Jellyfin 12.4 :** comme à midi (QSV, basse consommation, tons VPP, `EnableThrottling` à false), son FFmpeg et son pilote.
- **Données :** copies de `~/cmp/pf-data` (migrée de 51 à 68) et `~/cmp/jf-data` (port 8297, 127.0.0.1), dans `~/cmp/usages`, servies en services utilisateur (ProtoFlix sur 8397).
- **Le client,** `usages.py` (d'après `banc_portable.py`) : le navigateur du banc, H.264 8 bits et AAC jusqu'en 1080p, 12 Mb/s au plus côté Jellyfin. Cache des fichiers vidé avant chaque demande. « Premier » : de la demande à la fin du premier segment. « N s » : les N premières secondes, demandées aussi vite que servies, comptées après le premier segment (comme le `t30` de `banc_portable.py`). Processeur et mémoire : ceux du service (FFmpeg compris, son cgroup). Puce : temps des moteurs `video` (décodage, encodage) et `render` (filtres, tons) des processus du service, lu dans `fdinfo` (i915).
- **Les extraits :**
  - AV1 : `~/cmp/av1-4k.mkv`, le seul AV1 du N100. 3840×2160, 10 bits, sans étiquette HDR, 23,976 i/s, **10 s seulement**, 775 kb/s, sans son : on mesure donc « 10 s prêtes » ;
  - Dolby Vision 5 : `~/cmp/dv/dv5.mkv` (Mystery Box, profil 5, 3840×2160, 59,94 i/s, 30 Mb/s, E-AC-3, 40 s) ;
  - PGS : les extraits de 30 s de la session V2 (piste PGS fabriquée au format du disque) : Les Parfaits 1916×800 H.264 avec canevas 1080p, Heart 3840×1600 HEVC avec canevas 2160p ;
  - ASS stylé : Les Parfaits, même vidéo, un script fait pour l'occasion (lignes floutées et accentuées, une ligne en haut en jaune, un panneau qui tourne et se déplace pendant 30 s), DejaVu Sans jointe ;
  - TV en direct : une chaîne de test locale (`chan.py`), Les Parfaits 1080p H.264 + AC-3 de `banc-films` en boucle au rythme du film (`-re`), servie en MPEG-TS sur HTTP (un FFmpeg par client) et en HLS (segments de 2 s), déclarée aux deux serveurs par une liste M3U. Mesure : le premier segment, puis 30 s suivies au rythme du direct.
- **Passes :** une passe d'essai écartée (à froid, et les réglages du client à corriger), puis 2 passes de chaque, en alternant les serveurs. Écart entre les passes : 3 % au plus, sauf le premier segment HLS de Jellyfin.

| Usage | ProtoFlix : premier · N s · processeur · mémoire · puce | Jellyfin : premier · N s · processeur · mémoire · puce |
|---|---|---|
| AV1 4K 10 bits (10 s) | **0,37-0,38 s** · 1,45 s · 1,3 s · 407-420 Mo · vidéo 1,6 s, rendu 0,6 s | 1,29 s · **0,56-0,64 s** · 1,2-1,3 s · 480-492 Mo · vidéo 0,7-1,5 s, rendu 0,6 s |
| Dolby Vision 5 (30 s) | **0,81-0,82 s** · 18,2 s (1,65×) · **14,7-15,0 s** · **542-549 Mo** · rendu 16,8 s, vidéo 12,0 s | 3,0 s · **11,2 s (2,67×)** · 19,0-19,2 s · 831-854 Mo · rendu 12,1 s, vidéo 13,7 s |
| PGS, Parfaits 1080p (30 s) | 1,53-1,54 s · 16,5-16,7 s · **65,8-65,9 s** · 379-391 Mo · aucune (processeur seul, voir plus bas) | **1,20-1,29 s · 3,1-3,3 s · 8,2-8,6 s** · 357-363 Mo · `overlay_qsv` |
| PGS, Heart 4K (30 s) | 2,78-2,80 s · 25,6-25,7 s · **106,4-106,6 s** · 598 Mo · aucune | **1,50-1,71 s · 5,0-5,1 s · 15,0-15,1 s** · 660-667 Mo · `overlay_qsv` |
| ASS stylé, Parfaits (30 s) | **0,42 s · 6,5-6,6 s · 11,9-12,0 s · 300 Mo** · libass, encodage sur la puce (vidéo 3,1 s) | 2,89 s · 9,7-9,8 s · 13,0 s · 437-438 Mo · `subtitles=` puis `overlay_qsv` |
| TV, chaîne MPEG-TS | **2,56 s** (les deux passes) · 30 s suivies sans attente · **4,7 s** · 35 Mo · aucune | 3,30-3,39 s (9,1 s à l'essai) · sans attente · 14,9-15,3 s · 265-268 Mo · vidéo 2,7 s |
| TV, chaîne HLS | **0,16-0,17 s** · sans attente · **5,6-6,2 s** · 66-69 Mo · aucune | 0,58 et 2,81 s · sans attente · 14,0-15,3 s · 274-277 Mo · vidéo 2,7-2,8 s |

Mémoire : le pic du service au-dessus de son repos. Le boîtier montait à 75-79 °C pendant les PGS de ProtoFlix (processeur plein), à 46-68 °C ailleurs.

**Fidélité** (`fid.sh`, comme `qref.sh` : PSNR Y et SSIM Y du flux réellement servi). Enregistrement refait à part pour l'AV1 et le DV5 : la première version du client écrivait deux fois le premier segment, ce qui décalait le TS de Jellyfin (19 et 10 dB, faux). Références : la source réduite au lanczos pour l'AV1 ; pour le DV5, libplacebo (hable, `contrast_recovery=0`, `gamut_mode=clip`, RPU appliqué) par le FFmpeg de Jellyfin sur Vulkan, à la taille de sortie.

| Extrait | ProtoFlix | Jellyfin |
|---|---|---|
| AV1 4K → 1080p | **40,5 dB · 0,984 · 515 kb/s** | 39,8 dB · 0,988 · 3 391 kb/s |
| Dolby Vision 5 → 1080p SDR | **30,1 dB · 0,924** · 11,8 Mb/s · luma moyenne 103,0 | 18,9 dB · 0,807 · 11,6 Mb/s · luma moyenne 129,8 |

Luma moyenne de la référence DV5 : 104,9. Les 1 799 et 1 800 images y sont des deux côtés. Les deux images ont été regardées : couleurs justes chez les deux (le RPU est appliqué), mais Jellyfin sort nettement plus clair, le ciel brûlé. Même limite que plus haut : la référence est une courbe, pas un œil.

Ce qu'on en tire :
- **AV1** : premier segment 3,5 fois plus tôt chez nous. Jellyfin finit les 10 s plus vite, mais l'extrait est trop court et trop léger (775 kb/s) pour une vitesse : les deux décodent sur la puce. Même image à 0,7 dB près, à **un sixième du débit** : nous suivons le débit de la source, Jellyfin encode à 3,4 Mb/s.
- **Dolby Vision 5** : premier segment 3,7 fois plus tôt, 22 % de processeur et 36 % de mémoire en moins, et une image bien plus proche de la référence (+11 dB, luma moyenne à 2 près contre 25). Mais **Jellyfin va 1,6 fois plus vite** (2,67× contre 1,65×) : nos tons Vulkan occupent le moteur de rendu 16,8 s pour 18,2 s de conversion, c'est notre limite sur ce 4K à 60 i/s. Spectateurs non encadrés (pas le temps) ; d'après ces vitesses, 1 chez nous et 2 chez Jellyfin.
- **ASS stylé** : devant partout (premier segment 6,9 fois plus tôt, 30 s prêtes 1,5 fois plus tôt, 8 % de processeur en moins). Les deux incrustent avec le style (police jointe, lignes floutées, panneau qui tourne).
- **TV en direct** : nous ne réencodons pas la vidéo de la chaîne (H.264 déjà lisible : vidéo copiée, son en AAC), Jellyfin la réencode en `h264_qsv` à 11,4 Mb/s. D'où 3 fois moins de processeur, 4 à 8 fois moins de mémoire et la puce libre. Premier segment devant en TS (2,56 contre 3,3 s) comme en HLS (0,16 contre 0,58 à 2,8 s). Le retard en TS du portable (4,82 contre 3,32 s, 2026-12-01) est inversé ici.
- **PGS : nous perdons nettement, et c'est un défaut de `main`.** Voir ci-dessous.

**PGS : `overlay_vaapi` refusé, repli sur le processeur.** Pour les deux films, le serveur lance la chaîne de la puce, puis : « Failed to render parameter buffer: 18 (invalid parameter) » dans `overlay_vaapi`, nouvel essai en VAAPI pur (même erreur), puis « hardware chain failed, falling back to software ». Le film entier passe alors par le processeur : 66 et 107 s de processeur pour 30 s, 4 cœurs pleins.
- **La cause probable** : depuis 7096487a, `overlay_vaapi` met lui-même le canevas à l'échelle (`w`, `h`). Sa hauteur est `trunc(if(lt(iw/ih,1.6), H, W*ih/iw)/2)*2` : un canevas 16:9 sur un film en 2,4:1 donne 1916×1076 pour une image de 800 lignes, posée à y = −206. iHD refuse ce rectangle de destination qui sort de l'image. Reproduit à la main avec la même commande (`pgscard.sh … asis`) : même erreur, aucun segment.
- **Ce que la puce ferait** (estimation à la main, pas le serveur : la commande du serveur, le canevas d'abord recadré par le processeur à la forme de l'image, à la même place, puis mis à l'échelle par `overlay_vaapi` sur toute l'image) : 30 s des Parfaits en **3,0 s** (6,2 s de processeur), de Heart en **4,4 s** (7,9 s). Ce serait au niveau de Jellyfin (3,1-3,3 s et 5,0-5,1 s), avec moitié moins de processeur.
- À midi, avant 7096487a, le même extrait des Parfaits passait par la puce en 3,7 s (« N100 : HEVC 12 bits… »). 7096487a annonçait Heart en 5,8 s : ce n'est pas ce que donne `main` avec ce FFmpeg. À vérifier : si sa mesure tenait à un autre FFmpeg ou à une autre forme d'image.
- **Une deuxième chose vue** : sur Heart, le chemin processeur de ProtoFlix coupe la deuxième ligne du sous-titre au bas de l'image (le canevas 16:9, ramené à 1920×1080, est posé à y = −210 sur une image de 800 lignes et la dépasse de 70 lignes en bas), alors que Jellyfin réduit le canevas et la montre entière. La piste PGS est fabriquée : à revoir avec un vrai disque avant de conclure.

**Polices jointes.** Une première version de l'extrait ASS joignait DejaVu avec le type MIME `font/ttf` (le type enregistré aujourd'hui) : ffprobe y voit un codec « unknown », `fontAttachments` ne garde que `ttf` et `otf`, et ProtoFlix sert alors l'ASS en WebVTT (`subtitle_style_lost`). Avec `application/x-truetype-font` (le type habituel des MKV), il l'incruste. Un MKV qui étiquette ses polices `font/ttf` ou `font/otf` perd donc ses styles chez nous.

**Jellyfin, pour l'incrustation, demande `SubtitleMethod=Encode` dans l'URL** (comme son client web) : sans lui, même avec la piste choisie et un profil qui n'accepte les PGS et l'ASS qu'incrustés, il copie la vidéo et n'incruste rien.

**Corrigé le même jour (canevas recadré).** Le serveur recadre désormais le canevas à la partie que le processeur montrerait (même règle : calé sur la largeur, aux trois quarts), avant de l'envoyer à la puce ; `overlay_vaapi` le met ensuite à la taille de l'image, sans rien qui en sorte. Vérifié sur ce N100 avec le FFmpeg de la session V2 : Les Parfaits (1916×800) et un canevas 1920×1080 à deux bandes (une dans l'image, une dans la barre noire du disque), 30 s. Sans recadrage : refus (« Nothing was written »), comme le serveur. Avec : **4,19 s, 8,9 s de processeur**, contre 13,5 s et 50,2 s pour le graphe du processeur ; les deux images comparées à l'œil, bandes à la même place au pixel près. Le recadrage ne copie rien.

Reste à faire : remesurer Heart et Les Parfaits avec leur vraie piste par le serveur, et les spectateurs ; reconnaître les polices jointes par leur type MIME `font/*` et par leur extension ; le Dolby Vision 5 4K60 à 1,65× (tons Vulkan sur le moteur de rendu) ; encadrer les spectateurs DV5 et PGS une fois le correctif en place.

Fichiers : `~/cmp/usages/logs` sur le N100 (scripts `usages.py`, `chan.py`, `srv.sh`, `fid.sh`, `pgscard.sh`, le script ASS, `mesures.jsonl`, `qualite.jsonl`, `essai.jsonl`, `fid.txt`, journaux des deux serveurs, journaux FFmpeg de Jellyfin), copiés sur la tour dans le dossier temporaire de la session (`n100/usages-logs.tar`). Le reste de `~/cmp/usages` (serveur, FFmpeg, copies de données, extraits, enregistrements) est effacé, les services et la chaîne sont arrêtés, le N100 est revenu au repos (charge 0,66 et en baisse, aucun processus du banc). `~/cmp` n'a pas été touché.

#### N100, soir : PGS après 3f0e1b21, l'écart du Dolby Vision 5, l'interrupteur hybride à l'écran (2026-12-10, à partir de 17:19)

**Conditions.** Même N100, au repos au départ. Serveur de `main` 02f882ba (avec 3f0e1b21, le canevas PGS recadré avant `overlay_vaapi`), même FFmpeg V2 du portable, Jellyfin 12.4 réglé comme à midi, mêmes extraits et même client (`usages.py`) que la section précédente. Une passe d'essai écartée, puis 2 passes.

**PGS par le vrai serveur, après le correctif** (premier · 30 s prêtes · processeur · mémoire · puce) :

| Film | ProtoFlix | Jellyfin |
|---|---|---|
| Les Parfaits 1080p, canevas 1080p | **0,32-0,33 s · 2,79-2,83 s · 5,5 s** · **234 Mo** · rendu 1,3 s, vidéo 2,8 s | 1,21-1,31 s · 3,36-3,49 s · 9,0-9,7 s · 359-367 Mo · rendu 1,4 s, vidéo 2,6 s |
| Heart 4K, canevas 2160p | **0,45-0,46 s · 4,06-4,11 s · 7,5 s** · 583 Mo · rendu 2,7 s, vidéo 3,8 s | 1,52-1,72 s · 4,98-5,40 s · 14,3-16,5 s · 660-683 Mo · rendu 1,9 s, vidéo 3,5 s |

- **Le correctif tient** : plus aucun « Failed to render parameter buffer » ni repli dans le journal. Les Parfaits passent de 16,6 à **2,8 s** et de 66 à **5,5 s** de processeur ; Heart de 25,7 à **4,1 s** et de 107 à **7,5 s**.
- **ProtoFlix passe devant** sur les deux films : premier segment 3,5 à 4 fois plus tôt, 30 s prêtes 17 à 20 % plus tôt, **moitié moins de processeur**, moins de mémoire.

**Spectateurs, Heart avec PGS.** Les commandes exactes des deux serveurs relevées dans `/proc` pendant une vraie lecture (`cap.py`), puis n copies lancées ensemble sur les 30 premières secondes du fichier (`prof.py`, la méthode de `multi_jfvs.py`, sans le `-readrate` de ProtoFlix). Rejouées seules, elles donnent les vitesses des serveurs (ProtoFlix 4,4 s, Jellyfin 6,9 s).

| n | ProtoFlix : vitesse de la plus lente · processeur · mémoire | Jellyfin |
|---|---|---|
| 6 | | 1,089× · 102 s · 3,6 Go |
| **7** | **1,034×** · 77 s · 3,6 Go · boîtier 66 °C | 0,979× · 115 s · 4,2 Go · 84 °C |
| 8 | 0,898× · 90 s · 4,1 Go | 0,870× · 131 s · 4,8 Go |
| 9 | 0,798× · 102 s · 4,7 Go | 0,737× · 154 s · 5,3 Go |

**Heart avec PGS : 7 spectateurs pour ProtoFlix, 6 pour Jellyfin**, avec un tiers de processeur en moins à 7. Jellyfin réduit le canevas sur le processeur à chaque image (`scale=-1:800`), d'où son processeur et son boîtier à 84 °C. Les Parfaits n'ont pas été encadrés (manque de temps).

**Dolby Vision 5 en 4K60 : d'où vient l'écart.** Les deux commandes relevées :
- **ProtoFlix** : `-threads 1 -frame_queue_size 1`, décodage VAAPI, `scale_vaapi` en P010, `hwmap` vers Vulkan, `tonemap_protoflix_vulkan=trc=dovi:dynamic=1:vaapi_out=1`, retour en VAAPI puis QSV, `h264_qsv` basse consommation, `-async_depth 2`, 12 Mb/s.
- **Jellyfin** : `-threads 0`, décodage VAAPI, `setparams` (BT.2020 PQ), `scale_vaapi`, `hwmap` vers OpenCL, `tonemap_opencl` (bt2390, pic 100, `desat=0`, sans le RPU : `setparams` déclare simplement du PQ), retour en QSV, `h264_qsv` basse consommation, 11,6 Mb/s.

Chaque morceau rejoué seul, 30 s du fichier, une passe chacun (vitesse · processeur · moteurs de la puce) :

| Variante | Temps | Vitesse | Processeur | Rendu · vidéo |
|---|---|---|---|---|
| ProtoFlix, commande exacte | 19,1 s | 1,57× | 13,4 s | 16,7 · 12,1 s |
| Jellyfin, commande exacte | 12,8 s | 2,34× | 16,4 s | 10,9 · 12,3 s |
| Décodage + réduction seuls (les deux) | 7,4 s | 4,05× | 5,4-6,0 s | 4,9 · 7,0 s |
| Sans les tons, encodeur compris (ProtoFlix · Jellyfin) | 12,3 · 12,6 s | 2,43 · 2,38× | 11,8 · 11,4 s | 4,8 · 12,1 s |
| ProtoFlix, allers-retours VAAPI ↔ Vulkan sans le filtre | 7,5 s | 4,01× | 5,6 s | 4,9 · 7,0 s |
| ProtoFlix, tons Vulkan seuls (sans encodeur), `trc=dovi` | 20,0 s | 1,50× | 8,0 s | 17,3 · 9,1 s |
| idem, `trc=pq` (sans remise en forme du RPU, couleurs fausses) | 14,2 s | 2,12× | 7,3 s | 10,9 · 7,8 s |
| ProtoFlix, commande exacte en `trc=pq` | 13,4 s | 2,24× | 13,2 s | 10,4 · 12,3 s |
| ProtoFlix, `-threads 0` · sans `-frame_queue_size 1` · `-async_depth 4` · `dynamic=0` | 19,0-19,1 s | 1,57-1,58× | 12,9-13,1 s | 16,7-16,8 · 12,1-12,2 s |
| Jellyfin, `-threads 1` | 12,8 s | 2,34× | 16,5 s | 10,9 · 12,3 s |

Ce qu'on en tire :
- **Décodage, réduction, copies entre API et encodeur : à égalité.** Les allers-retours VAAPI ↔ Vulkan ne coûtent rien (7,5 contre 7,4 s). Les fils, la file de FFmpeg, la profondeur de l'encodeur et le pic dynamique ne changent rien.
- **Tout l'écart est dans nos tons Vulkan**, sur le moteur de rendu de la puce : seuls, ils l'occupent 17,3 s pour 1 800 images 1080p (environ 9,6 ms par image, dont 4,9 s de réduction), plus que l'encodeur entier. Chez Jellyfin, l'OpenCL ne coûte qu'environ 6 s de rendu et passe en même temps que l'encodeur (12,8 s avec, 12,6 s sans).
- **La moitié vient de la remise en forme Dolby Vision** (le RPU appliqué à chaque pixel) : en `trc=pq`, même shader sans elle, le rendu tombe de 17,3 à 10,9 s et la commande entière passerait à **2,24×**, au niveau de Jellyfin (2,34×). Sans elle, notre shader coûte autant que `tonemap_opencl` (environ 6 s de rendu chacun, réduction retirée) ; le reste (13,4 contre 12,8 s) tient au recouvrement avec l'encodeur.
- **Peut-on combler l'écart ?** Oui, a priori par le shader, pas par la chaîne : calculer la remise en forme du RPU une fois par scène dans une table 3D, au lieu de l'évaluer à chaque pixel, en ramènerait la plupart (le `trc=pq` en donne la borne : 2,24×). Pas fait ici : c'est du code.
- **Spectateurs DV5 4K60** (même méthode) : ProtoFlix **1** (1,57× ; 2 à 0,75×), Jellyfin **2** (1,155× ; 3 à 0,77×).
- Rappel de la section précédente : notre image DV5 est bien plus proche de la référence (30,1 contre 18,9 dB), justement parce que nous appliquons le RPU et que Jellyfin le saute. Comparer à Jellyfin en `trc=pq` serait donc juste en vitesse, pas en image.

**L'interrupteur hybride dans l'écran de gestion web, avec la puce Intel.** Un second serveur jetable : même binaire, dossier de données neuf (le mot de passe du compte du banc n'a pas été lu), compte administrateur créé par l'écran d'installation du web. Le web est la construction de `web/dist` du dépôt (042da941), servie par le serveur (`PROTOFLIX_WEB_DIR`) et vue dans le navigateur intégré par un tunnel SSH.
- **Il s'affiche** : Gestion › Serveur › Mode d'énergie › « Régler chaque détail », « Décoder sur le processeur quand la carte est pleine », éteint par défaut. Le serveur le propose (`hybrid_available: true`).
- **En le basculant** :
  - `PUT /api/v1/admin/server/transcoding` → 200, et le message « Décodage sur le processeur activé pour les prochaines conversions » ;
  - le mode passe en « Personnalisé », et son estimation passe de « 8 lectures 4K HDR à la fois » à **« 9 »** et de « Le processeur reste libre » à « 100 % du processeur en pleine charge » ;
  - le journal écrit `placement set … hybrid:true` puis `power mode changed … mode:custom, hybrid:true` ;
  - éteint de nouveau, tout revient (8 lectures, `hybrid:false`).
- **Ce qu'il fait vraiment, allumé** : 10 spectateurs de Heart 4K (5 comptes, 2 chacun, un appareil chacun). Les **8 premiers vont sur la puce, décodés par elle** (`-hwaccel vaapi`, `scale_vaapi`, `h264_qsv`). **Les 9e et 10e sont refusés** (503, « too many conversions are running on the server »). **Aucune conversion hybride.**
- **Pourquoi, d'après le code** : sur cette puce, le banc a mesuré 8 décodages, donc ses places sont « partagées » (`DecodePlaces`, `pooled`). Le mode hybride n'y fait que décoder sur le processeur *dans* les places de la carte, au-delà des décodages qu'elle tient ; il n'en ajoute pas (`manager.go` : « Its hybrid ones are in its places: none beyond them »). Ici ce sont 8 places pour 8 décodages, donc il ne sert jamais.
- **Trois choses à corriger ou vérifier** :
  - l'estimation de l'écran (« 9 lectures ») ne correspond pas à ce que fait le serveur (8, puis refus) ;
  - le refus `ErrBusy` n'écrit rien au journal (contrairement à « chain refused ») : on ne sait pas lequel des chemins a refusé sans lire le code ;
  - `GET /api/v1/admin/transcoding/placement` montrait `runs: 0, load: 0` pour la puce pendant que 8 conversions tournaient.
- Limite par compte vue en passant : 2 conversions à la fois (« this account already holds as many conversions as it may »).

Fichiers : `~/cmp/usages/logs` sur le N100 (en plus de ceux de l'après-midi : `pgs.jsonl`, `prof.jsonl`, `hybride.txt`, les commandes relevées `cmd-*.json`, `cap.py`, `prof.py`, `hyb.py`, journaux des deux serveurs), copiés sur la tour (`n100/usages-logs-soir.tar` du dossier temporaire de la session). Tout le reste est effacé (serveurs, FFmpeg, web, données, extraits, comptes de test avec le serveur jetable), les services et les tunnels sont arrêtés, le N100 est revenu au repos (charge 0,33 et en baisse, aucun processus du banc). `~/cmp` n'a pas été touché.

**Suites, le même soir (18:40-19:00)** :
- **Corrigé dans le serveur** (26787bea, d'une autre session, puis d854bcd0) : un refus `ErrBusy` écrit « transcoding: refused » avec sa raison (`runs`, `card_places`, `card_full`, `card_full_no_processor_encoder`, `hybrid_no_card_memory`, `every_chain_full`). La vue de placement compte les conversions sans chaîne nommée sur la carte. L'estimation n'ajoute plus de 4K hybride à une carte aux places partagées (26787bea) ni, avant le banc, à une carte qui compte la part de chacune (`EncodeCost`, le N100 : d854bcd0). L'interrupteur hybride n'est plus proposé là où le banc n'a vu aucun hybride tenir (d854bcd0).
- **Correction de l'analyse ci-dessus** : la puce du N100 n'a pas de places partagées (`DecodePlaces` vaut 0, il ne sert que pour Nvidia). Le 9e spectateur était refusé parce qu'un hybride n'entre que si sa part du moteur vidéo, comptée décodage compris, tient encore. En 4K, ce moteur est plein avant. Les « 9 lectures » venaient de l'estimation provisoire (le banc du serveur jetable était encore « en cours ») : 8 sur la carte plus 1 hybride, sans tenir compte du coût.
- **Premier essai sur le shader DV, sans gain.** Les puissances de la remise en forme sont calculées une fois pour les trois composantes, et les coefficients sont lus par blocs de 4 et 3. Ancien et nouveau FFmpeg, même construction, en alternance, 3 passes chacun (`ab.sh`, une passe froide de chaque écartée) :

| DV5 4K60, 30 s | Ancien | Nouveau |
|---|---|---|
| Commande exacte | 19,09-19,19 s (1,56-1,57×) · rendu 16,8 s | 19,70-19,77 s (1,52×) · rendu 17,4 s |
| Tons seuls, sans encodeur | 19,97-20,00 s · rendu 17,3 s | 20,32-20,46 s · rendu 17,7-17,8 s |
| 2 spectateurs | 0,728× | 0,704× |

  L'image est identique au bit près (2 s téléchargées après les tons : même MD5, PSNR infini). Mais le nouveau est 3 % plus lent : le calcul n'est pas ce qui coûte, le compilateur d'Intel le faisait déjà bien. Ce shader n'est pas gardé.
- **Deuxième essai (19:25-19:31), commité en 7bfd17d8 puis remplacé par le troisième** : chaque groupe de 256 invocations copie une fois les coefficients du RPU (705 valeurs) dans sa mémoire partagée. Chaque pixel les y lit, au lieu d'aller les chercher dans le tampon à des adresses qui changent d'un pixel à l'autre. Même méthode :

| DV5 4K60, 30 s | Ancien | Mémoire partagée |
|---|---|---|
| Commande exacte | 19,08-19,15 s (1,57×) · rendu 16,8 s | **18,52-18,56 s (1,62×)** · rendu 16,2 s |
| Tons seuls, sans encodeur | 19,86-19,99 s · rendu 17,2-17,3 s | 19,33-19,56 s · rendu 16,7-16,9 s |
| 2 spectateurs | 0,732× | 0,726× |

  Image identique au bit près (même MD5, PSNR infini). **3 % de gagné, rien de plus.** La remise en forme garde environ 5,9 s de rendu par 30 s ; Jellyfin, qui ne l'applique pas, reste à 2,34×. Ni le calcul ni la lecture des coefficients ne l'expliquent. La piste restante est de changer de méthode : évaluer la courbe du RPU une fois par image dans une table (1D pour les polynômes, 3D pour les MMR), au prix d'une image qui n'est plus exactement celle du filtre du processeur. À mesurer contre la référence avant de choisir.
- **Troisième essai, gardé à la place du deuxième (20:31-20:37)** : la remise en forme en table. À chaque nouveau RPU, le filtre calcule sur le processeur le L'M'S' remis en forme aux 33×33×33 points de la plage de chaque composante (575 Ko). La carte le lit par interpolation trilinéaire au lieu d'évaluer les courbes à chaque pixel. Un RPU dont les courbes ne changent pas (la plupart des images d'une scène) relit la même table. Même méthode :

| DV5 4K60, 30 s | Ancien (exact) | Table 33³ |
|---|---|---|
| Commande exacte | 19,13-19,17 s (1,57×) · rendu 16,8 s · processeur 13,4-13,5 s | **16,25-16,28 s (1,85×)** · rendu 13,9 s · processeur 13,1-13,3 s |
| Tons seuls, sans encodeur | 19,84-20,00 s · rendu 17,2-17,3 s | 17,70-17,73 s · rendu 14,9 s |
| 2 spectateurs | 0,716× | **0,926×** |

  **+18 %, et 2 spectateurs à 0,93× au lieu de 0,72×.** L'image n'est plus identique au bit près, mais l'écart ne se voit pas : 120 images téléchargées après les tons donnent 68,2 dB en luma (u 75,9, v 73,2) contre la sortie exacte, 58,5 dB pour la pire image. Le processeur ne coûte pas plus. Jellyfin reste devant (2,34×, sans appliquer le RPU) : il reste environ 3,5 s de rendu par 30 s par rapport au mode PQ (13,9 contre 10,4 s), surtout les trois PQ→linéaire et la matrice, comme en HDR10.
  Le filtre CUDA évalue toujours les courbes à chaque pixel.
- **Les autres cartes Vulkan, sur le portable (22:04-22:13)** : Ubuntu installé, le portable au repos (charge 0,24), le même `dv5.mkv` (même MD5). Ancien et nouveau FFmpeg en alternance, 3 passes chacun après une passe chaude, 30 s (`ab-portable.sh`, mesures dans `/opt/pf/formats-v2/dovi-opt/ab-portable.jsonl`). Sur l'iGPU AMD, la chaîne du serveur : décodage Vulkan, `scale_vulkan`, nos tons, `h264_vulkan`. Sur la RTX 3050 (pilote 620.73), le filtre Vulkan seul : le serveur y prend le filtre CUDA.

| 30 s de DV5 4K60 | Ancien | Table 33³ |
|---|---|---|
| iGPU AMD (RADV Renoir), chaîne entière | 20,01-20,22 s | 20,02-20,50 s |
| iGPU AMD, tons sans encodeur | 13,29-13,99 s | 13,30-14,03 s |
| RTX 3050, avec `h264_vulkan` | 4,74-4,78 s | 4,74-4,75 s |
| RTX 3050, tons sans encodeur | 4,71-4,76 s | 4,70-4,75 s |

  **Rien de gagné ni de perdu ailleurs.** Sur l'AMD, c'est l'encodeur qui limite (13,3 s sans lui, 20 s avec) ; sur la RTX, le décodeur (6,3×). Les tons n'y étaient pas le goulot. Même écart d'image que sur le N100 : 68,2 dB en luma sur les deux cartes, 58,5 dB pour la pire image. Le gain est donc propre au N100, où le moteur de rendu limitait.
- **Dernières mesures sur le N100, le même soir (21:19-21:44)** : serveur construit depuis main 6618d6f9 (avec la table, d854bcd0 et 26787bea), FFmpeg de la table 33³, Jellyfin 12.4 comme à midi. Données copiées de `~/cmp/pf-data` et `~/cmp/jf-data`, mêmes extraits, `usages.py` et `prof.py` inchangés.
  - **DV5 4K60 par le vrai serveur** (une passe d'essai écartée, 2 passes) : ProtoFlix sort son premier segment en **0,87-0,88 s**, 30 s prêtes en **15,4 s (1,95×)**, 14,6-14,7 s de processeur, 531-558 Mo, rendu 14,0 s. Jellyfin : 3,0 s, 11,2 s (2,67×), 19,8-21,6 s de processeur, 830-862 Mo, rendu 12,1 s. À midi, ProtoFlix était à 1,65× par le même chemin. Jellyfin reste plus rapide (sans appliquer le RPU), mais ProtoFlix démarre 3,4 fois plus tôt, avec un quart de processeur et un tiers de mémoire en moins.
  - **Spectateurs, Les Parfaits avec PGS** (commandes exactes relevées par `cap.py`, rejouées n fois ensemble par `prof.py`, serveurs arrêtés) :

| n | ProtoFlix | Jellyfin |
|---|---|---|
| 1 | 3,08 s (9,7×) · 5,1 s de processeur | 4,80 s (6,3×) · 9,3 s |
| 8 | 1,285× · 61,6 s · 1,5 Go | 1,256× · 71,3 s · 2,6 Go |
| 9 | | **1,107-1,111×** · 80-81 s · 2,9 Go |
| **10** | **1,025-1,026×** · 77,5-78 s · 1,9 Go · boîtier 63 °C | 0,997-0,998× · 90 s · 3,3 Go · 73 °C |
| 11 | 0,93× | |
| 12 | 0,852× | 0,835× |

  **10 spectateurs pour ProtoFlix, 9 pour Jellyfin**, avec 14 % de processeur et 40 % de mémoire en moins à 10. Avec Heart (7 contre 6), le PGS est gagné sur les deux films.
  - **Quatrième essai sur le shader, écarté** : la table remplie directement en lumière linéaire BT.2020 (PQ→linéaire et matrice faits sur le processeur). La commande exacte passe à 16,07-16,09 s contre 16,25-16,29 s pour la table actuelle (+1 %), 2 spectateurs à 0,948× contre 0,893×. Mais l'image perd 10 dB contre la sortie exacte : 58,6 dB en luma en moyenne, 54,0 dB pour la pire image, contre 68,2 et 58,5. La table reste en L'M'S'. Mesures : `ab4.jsonl`.
  - **Fidélité de la table sur tout l'extrait** (`fidfull.sh`, 2 403 images, 40 s, sortie exacte et table comparées image par image par des tubes) : **PSNR 63,9 dB en luma (u 72,5, v 71,6), pire image 56,7 dB, aucune sous 50 dB ; SSIM 0,99976.** Invisible.
- Constructions : `/opt/pf/formats-v2/dovi-opt` sur le portable, avec le conteneur `pf-dovi-build` gardé pour reconstruire en quelques minutes (`make` dans `/work`). Mesures : `ab.jsonl` (premier essai), `ab2.jsonl` (deuxième), `ab3.jsonl` (troisième), `ab4.jsonl` (quatrième), `dv-serveur.jsonl`, `parfaits-spect.jsonl` et `fidfull-psnr.log`, dans `~/cmp/usages/logs` sur le N100.

#### N100, matin : la 1.2.0 publiée, HEVC 10 bits, ASS stylé, TV en direct (2026-12-11, 08:28-09:30)

Le N100 du collègue au repos (charge 0,01-0,08 au départ), compte protoflix seul. L'archive amd64 de la 1.2.0 a été téléchargée sur le N100 depuis `updates.protoflix.club`, et sa somme est celle de `latest.json` (07401c5e…). Le serveur répond `1.2.0` / `7a43b748`. Jellyfin 12.4 et les mêmes données que la veille. Les scripts `usages.py`, `cap.py` et `prof.py` sont ceux de la veille (`usages.py` accepte maintenant les codecs du client dans `PF_VIDEO`, `prof.py` copie un dossier dans chaque copie avec `PROF_SEED`).

- **La 1.2.0 contient bien la table DV5.** Sa FFmpeg et ma construction de la veille, alternées 3 fois sur la commande DV5 : 16,29-16,31 s contre 16,28-16,33 s (1,84×), images identiques au chiffre près (PSNR face à la sortie exacte : 68,19 dB en luma, pire image 58,45 dB, pour l'une comme pour l'autre). Par le vrai serveur 1.2.0 : premier segment en **0,87-0,90 s**, 30 s en **15,37 s (1,95×)**, comme la veille. Un premier passage à 18,2 s (1,65×) avait tourné avec l'ancienne FFmpeg, laissée liée par le script de comparaison. Il est écarté.
- **PGS par la 1.2.0** : les commandes relevées sont les mêmes que la veille (mêmes arguments, au chemin de FFmpeg près). Les Parfaits : 10 spectateurs à 1,015-1,018×, 11 à 0,921×. Heart : 7 à 0,997-1,009×, 8 à 0,875×. Ce matin, Heart à 7 donnait 1,005-1,006× avec l'ancienne FFmpeg et 1,009× avec la 1.2.0, alternées. C'est donc la machine, un peu moins rapide que la veille (1,034×), pas la version. Jellyfin à 7, le même matin : 0,948-0,963×. **Toujours 10 contre 9 et 7 contre 6.**
- **HDR vers SDR en HEVC 10 bits** (nouveau en 1.2.0), Forrest 4K HDR10 vers 1080p :
  - client H.264 : `tonemap_protoflix_vulkan` puis `h264_qsv`, 30 s en 3,67-3,68 s par le serveur ;
  - client qui annonce le HEVC 8 et 10 bits : `tonemap_protoflix_vulkan=…:p010=1` puis `hevc_vaapi -profile:v main10`, 4,17-4,18 s ;
  - même processeur (4,1-4,2 s), premier segment à 0,37-0,40 s pour les deux.

| n | H.264 8 bits | HEVC 10 bits |
|---|---|---|
| 1 | 4,08 s (7,3×) · vidéo 3,68 s | 4,59 s (6,5×) · vidéo 4,23 s |
| 6 | 1,291× · 25,5 s de processeur | **1,131×** · 44,6 s |
| **7** | **1,099-1,102×** · 29 s · 2,4 Go | 0,965-0,966× · 58 s · 2,9 Go |
| 8 | 0,953× | 0,840× · 74 s |
| 10 | 0,757× | 0,661× · 101 s |

  **7 spectateurs en H.264, 6 en HEVC 10 bits.** L'encodeur HEVC prend 15 % de plus au moteur vidéo, environ 0,5 ms de plus par mégapixel de sortie que le H.264 de QSV. Son processeur monte aussi bien plus vite (58 s contre 29 s à 7). Le serveur compte une sortie HEVC comme « non mesurée », au moins un cinquième de la carte (`n100Cost`). Il en laisse donc entrer 5 là où 6 tiennent : c'est prudent, pas faux. Réglé ensuite (même matin) : `n100EncodeHEVC10` = 1,72 + 0,50 = 2,22 ms par mégapixel de sortie, pour le HEVC Main 10 après les tons de la carte en 10 bits seulement. Le modèle donne 6 Forrest (27,1 s pour 30 s, un 7e à 31,7 s) et 4 Interstellar, jamais plus qu'en H.264. Les autres sorties HEVC restent « non mesurées ». Vérifié sur le N100 avec un serveur jetable de cette branche (données vides, administrateur de test, 4 comptes invités, un appareil par lecture, `hyb2.py`) : 8 lectures de Forrest en HEVC 10 bits l'une après l'autre, **6 admises sur la puce et la 7e refusée** (503 `resources_exhausted`) ; en H.264, 7 admises et la 8e refusée, comme avant.
- **ASS stylé** (l'extrait de la veille refait : Les Parfaits, `style.ass`, DejaVu Sans jointe, 60 s) :
  - **La police jointe étiquetée `font/ttf` n'était toujours pas reconnue par la 1.2.0** : le sous-titre partait en WebVTT (`subtitle_style_lost`). FFmpeg ne connaît pas ce type MIME, ni `font/otf`, `font/sfnt` et `font/collection` (RFC 8081), et appelle la piste « unknown ». Corrigé côté serveur dans ee2b6147 : l'analyse reconnaît une police par ces types MIME, ou par son extension quand le type est absent ou générique. Analyse en version 7, ce qui fait réanalyser les fichiers. Vérifié sur le N100 avec un serveur construit depuis cette branche : l'extrait `font/ttf` est incrusté, par la même commande que l'extrait `application/x-truetype-font` (`ass=f=styled.ass:fontsdir=fonts`, mêmes arguments au débit près).
  - Par le serveur : premier segment en 0,41-0,43 s (0,62 s à froid), 30 s en 6,69-6,70 s, 11,9-12,2 s de processeur.
  - **Spectateurs** (commandes relevées, rejouées par `prof.py`, le dossier de la conversion recréé avec le script et la police) :

| n | ProtoFlix (libass puis `h264_vaapi`) | Jellyfin (`subtitles=` puis `overlay_qsv`) |
|---|---|---|
| 1 | 7,01 s (4,3×) · 11,5 s de processeur · 219 Mo | 12,89 s (2,3×) · 12,8 s · 377 Mo |
| 4 | 2,171× · 52 s | 1,779× · 58 s |
| 6 | 1,464× · 79 s · 1,5 Go | 1,287× · 88 s · 2,3 Go |
| 7 | | **1,116×** · 103 s · 2,8 Go · boîtier 83 °C |
| **8** | **1,100×** · 107 s · 2,0 Go · 81 °C | 0,976× · 118 s · 3,1 Go |
| 9 | 0,976× · 120 s | |
| 10 | 0,876× | |

  **8 spectateurs pour ProtoFlix, 7 pour Jellyfin.** Le processeur limite des deux côtés (libass), et le boîtier monte à 81-84 °C.
- **TV en direct par la 1.2.0** (`chan.py`, une passe d'essai écartée, 2 passes) : TS, premier segment en 2,56 s contre 3,31-3,32 s pour Jellyfin ; HLS, 0,16-0,32 s contre 0,59-1,81 s. 4,5-5,3 s de processeur contre 13,3-15,5 s, 25-53 Mo contre 263-277 Mo. Comme la veille : la vidéo de la chaîne est copiée, et Jellyfin la réencode.
- Fichiers : `rel120.jsonl`, `ab5.jsonl` et les commandes relevées (`cmd-pf-forrest-h264.json`, `cmd-pf-forrest-hevc10.json`, `cmd-pf-parfaits-ass.json`, `cmd-jf-parfaits-ass.json`), dans `~/cmp/usages/logs` sur le N100.

#### N100 : Plex face à ProtoFlix, sans Plex Pass (2026-12-11, 21:13-22:20)

**Conditions.**
- **La machine :** le N100 du collègue (Ubuntu 26.04.1, noyau 7.0.0-44), compte protoflix, au repos au départ de chaque passe (charge sur 1 min sous 0,5).
- **Plex Media Server 1.43.6.11212-fa660d0cd :**
  - le `.deb` officiel (sha1 vérifiée contre `plex.tv/api/downloads/5.json`), extrait dans `~/plex` sans root et lancé en service utilisateur (`usg-plex`) ;
  - **non réclamé, sans compte plex.tv, donc sans Plex Pass** ;
  - depuis 127.0.0.1, il répond sans jeton ; le port 32400 n'est pas joignable depuis Internet (vérifié) ;
  - réglages d'origine (`veryfast`, mémoire tampon de 60 s). Les réglages « accélération matérielle » et « mappage des tons » n'apparaissent même pas dans `/:/prefs` : ce sont des fonctions du Plex Pass.
- **ProtoFlix :** serveur jetable de `main` (après d354b3e9), avec le FFmpeg de la 1.2.0 publiée (paquet `protoflix-1.2.0-linux-amd64.tar.gz`, sha256 07401c5e…), mode équilibré, données neuves.
- **Le client, `usages.py` :**
  - un navigateur qui accepte H.264 8 bits et AAC jusqu'en 1920×1080, 12 Mb/s au plus. Côté Plex, il se présente comme Plex Web sur Chrome, avec la même limite dans `X-Plex-Client-Profile-Extra`, et passe par `/video/:/transcode/universal/decision` puis `start.m3u8`, sous-titres en `burn` ;
  - cache des fichiers vidé avant chaque demande ;
  - « premier » : de la demande à la fin du premier segment ; « 30 s » : les 30 premières secondes, demandées aussi vite que servies.
- **Les extraits :** les mêmes fichiers que pour Jellyfin le 10 (« Autres usages sur le N100 »), liés en dur dans la bibliothèque de chaque serveur.
- **Passes :** une passe à froid écartée, puis 2 passes de chaque, en alternant. Écart entre les passes : 2 % au plus.

| Extrait | ProtoFlix : premier · 30 s · processeur · mémoire | Plex : premier · 30 s · processeur · mémoire |
|---|---|---|
| Forrest 4K HDR10 | **0,38 s · 3,7 s · 4,2 s** · 369 Mo · puce (rendu 3,0 s, vidéo 3,8 s) | 1,06-1,10 s · 12,7-13,0 s · 50,5 s · 530 Mo · processeur seul |
| Interstellar 4K HDR10 | **0,42-0,43 s · 5,1 s · 7,8 s** · 457 Mo | 1,15-1,16 s · 14,0-14,1 s · 57,5 s · 664 Mo |
| Heart 4K SDR | **0,28-0,30 s · 3,5 s · 5,2 s** · 316 Mo | 1,26 s · 17,0 s · 70,2 s · 455 Mo |
| AV1 4K 10 bits (10 s) | **0,35-0,37 s · 1,45 s · 1,3 s** · 414 Mo | 0,94 s · 2,75 s · 11,6 s · 592 Mo |
| Dolby Vision 5 (30 s) | **0,87-0,88 s · 15,4 s (1,95×)** · 14,5 s · 560 Mo | **refusé** : « File is unplayable. DoVi (Profile 5) color space is not supported. » |
| PGS, Heart 4K | **0,45 s · 4,1 s · 7,7 s** · 596 Mo | 1,45-1,46 s · 18,5 s · 74,5 s · 514 Mo |
| PGS, Les Parfaits 1080p | **0,31-0,33 s · 2,8 s · 5,5 s** · 235 Mo | 0,60-0,61 s · 6,4 s · 24,5 s · 291 Mo |
| ASS stylé, Les Parfaits | **0,42 s** · 6,7-6,8 s · **12,0 s · 304 Mo** | 0,55 s · **6,0 s** · 22,8 s · 280 Mo |

Mémoire : le pic du service au-dessus de son repos. Le boîtier montait à 75-83 °C pendant chaque conversion de Plex (processeur plein), à 51-71 °C chez nous.

**La commande de Plex** (son journal) : `Plex Transcoder` (son FFmpeg) avec `scale` puis `libx264 -preset veryfast -crf 19`, `-maxrate 10825k`, et des options de vitesse (`subme=0:me=dia:partitions=none`). Le son passe en **MP3 stéréo** (`libmp3lame`), même avec un profil qui demande de l'AAC. Les segments durent 1 s. Les PGS sont incrustés par `overlay` (canevas ramené à la taille de l'image) ; l'ASS par `inlineass`, avec la police jointe.

**HDR vers SDR : Plex ne mappe pas les tons.** Sans Plex Pass, Plex réencode le HDR10 en H.264 8 bits en gardant l'étiquette BT.2020/PQ (`color_transfer=smpte2084`). Aucun navigateur ne l'affiche en HDR : sur un écran SDR, l'image sort terne et grise (regardée sur Interstellar, à 12 s). Fidélité mesurée comme le 10 (`qref.sh` : PSNR Y et SSIM Y des 30 s réellement servies, contre `~/cmp/refs`, réduite au lanczos) :

| Extrait | ProtoFlix | Plex |
|---|---|---|
| Forrest 4K HDR10 | **38,4 dB · 0,974** · 3,6 Mb/s · luma moyenne 69,5 | 27,6 dB · 0,959 · 4,1 Mb/s · luma 68,2 |
| Interstellar 4K HDR10 | **37,7 dB · 0,982** · 5,5 Mb/s · luma 71,7 | 21,2 dB · 0,936 · 2,7 Mb/s · luma 63,7 |
| Heart 4K SDR | 40,5 dB · 0,977 · 12,4 Mb/s | **41,9 dB · 0,978 · 5,8 Mb/s** |

Lumas moyennes des références : 69,6 (Forrest), 71,4 (Interstellar), 84,4 (Heart). Débits : vidéo seule.

**Spectateurs tenus,** avec le client de Jellyfin et de ProtoFlix (`pxspect.py`, d'après `pfspect.py`) :
- les règles de lecture : départ à 10 s chargées, lecture à 1×, 30 s d'avance au plus ;
- un client Plex Web par spectateur ;
- les films : les trois films refaits 5 fois bout à bout (10 min) ;
- le déroulé : un spectateur toutes les 30 s, 8 min chacun ;
- le relevé : `mon.py` toutes les 2 s.

| Spectateurs | Premier segment | Arrêts, attente totale en 8 min | Processeur (moyenne) · boîtier |
|---|---|---|---|
| 2 (Forrest, Interstellar) | 1,07 · 2,23 s | **0 · 0** | 3,73 cœurs sur 4 · 49 → 86 °C |
| 3 (+ Heart) | 1,08 · 2,09 · 3,68 s | 151 · 288 · 247 arrêts ; 66 · 106 · 185 s | 3,97 · 47 → 86 °C |
| 4 (+ Forrest) | 1,26 · 2,19 · 3,43 · 3,90 s | 175 · 255 · 207 · 238 ; 137 · 183 · 259 · 175 s | 3,92 · 61 → 86 °C |

À 3 et 4 spectateurs, certaines lectures se sont arrêtées en route : un segment n'est jamais venu en 60 s (« segment never came »). Plex ne refuse personne : il accepte chaque spectateur, et tous ralentissent ensemble.

- **Sans Plex Pass, Plex tient 2 spectateurs 4K sur ce N100, ProtoFlix 6** (même client, 2026-12-11 à 13:55, « ProtoFlix avec le même client »), et ProtoFlix refuse net le 7e au lieu de faire hoqueter tout le monde. Jellyfin, avec la carte : 4.
- **Premier segment 1,3 à 4,3 fois plus tôt chez nous, 30 s prêtes 1,9 à 4,9 fois plus tôt**, sauf l'ASS stylé : là, Plex finit ses 30 s un peu avant (6,0 contre 6,8 s), avec deux fois notre processeur.
- **Le HDR est le vrai écart** : Plex sans abonnement envoie une image délavée (21 à 28 dB), et refuse le Dolby Vision 5.
- **Là où Plex fait mieux : Heart en SDR, 1,4 dB au-dessus de nous à moins de la moitié du débit.** C'est x264 (`veryfast`, CRF 19) contre notre `h264_qsv` à 12 Mb/s : à la même taille, le codeur logiciel donne une meilleure image par bit, au prix de 14 fois plus de processeur. Rien à changer pour le N100, mais à garder en tête pour le mode « processeur seul ».
- **Pas mesuré :**
  - Plex avec Plex Pass (carte vidéo, tons) : il faut un abonnement ;
  - ProtoFlix en processeur seul sur ces mêmes extraits : il n'y a pas d'interrupteur pour couper la carte au serveur. Le 30-11 (« premier segment sur le processeur seul ») donne une idée ;
  - la TV en direct : chez Plex, elle exige le Plex Pass et un tuner, pas une liste M3U.

**Essai de la migration depuis Plex** (pour la session « Migration depuis Plex », même Plex, non réclamé, `api_key` bidon) :
- **L'instance :** ProtoFlix à part, sur 127.0.0.1:8199, données dans `/tmp/pf-plex` (effacées ensuite), avec les mêmes dossiers que Plex.
- **Les états dans Plex :**
  - vus : Forrest et Heart, épisodes 1 et 2 ;
  - avancées : Forrest vu puis repris à 80 s, Interstellar à 61 s, Odyssée à 75 s, épisode S02E04 à 70 s ;
  - Plex ne garde une avancée qu'au-delà de 60 s environ : rien sur les épisodes de 20-30 s ;
  - un film corrigé et verrouillé : titre, titre d'origine, résumé et genres.
- **Binaire dc0bb19d, 3 défauts trouvés :**
  - les verrous n'étaient jamais lus : les éléments `Field` ne sont que dans `/library/metadata/{id}`, pas dans `/library/sections/{k}/all`, même avec `includeGuids=1` ;
  - rien n'était écrit tant que le propriétaire n'était pas relié à la main ;
  - la série ressortait non retrouvée (chemin vide).
- **Binaire 837e0a27, corrigé :**
  - correspondance : 19 éléments retrouvés par leur chemin (les 3 non retrouvés sont la section « Long » du banc, absente de ProtoFlix) ;
  - « Administrator » relié seul à l'administrateur (`auto_by: admin`) ;
  - premier import : progress 7, history 3, locked 4 ;
  - second import : tout en `kept` (14) ;
  - `plex_tv: true` : « refused », et la migration continue ;
  - durées : aperçu et import en 0,02-0,06 s, 0,15-0,59 s avec plex.tv ;
  - Plex n'a reçu que des GET, dont un seul `/library/metadata/…` par appel (un lot de 14 clés) ;
  - `/accounts` d'un Plex non réclamé : un seul compte, id 1, « Administrator ».
- **Pas faisable ici :**
  - l'utilisateur géré : il faut un compte plex.tv ;
  - l'ancien agent : Plex 1.43.6 ne propose plus que `tv.plex.agents.movie` et `none`, et refuse `com.plexapp.agents.imdb` ou `themoviedb` (400).

Fichiers sur le N100 :
- `~/cmp/usages` : `usages.py`, `pxspect.py`, `srv.sh`, `{pf,px}-{froid,p1,p2}.jsonl`, `spect-px{2,3,4}.jsonl`, `mon-px*.jsonl`, enregistrements `q1`, `q2` ;
- `~/plex/mig` : réponses brutes de la migration ;
- Plex reste installé dans `~/plex` pour la suite.

#### N100 : notre AAC face à `libfdk_aac`, remesuré (2026-12-11, 22:27-22:50)

**Conditions.**
- **La machine :** N100 du collègue, compte protoflix, au repos avant chaque passe (charge sur 1 min sous 0,3, puis 2 s).
- **Notre AAC :** le FFmpeg de la 1.2.0 publiée (sha256 du paquet 07401c5e…), avec `0021` à `0035`. `0106` (passe avant en NEON) ne joue que sur aarch64 : pour x86, ce FFmpeg est celui de `main`.
- **`libfdk_aac` :** le FFmpeg 8.1.3-Jellyfin de `~/cmp/jfff`.
- **Le son :** 30 s déjà décodées (PCM f32, 48 kHz), Heart (E-AC-3 5.1) et Interstellar (DTS 5.1), plus leur réduction en stéréo (`-ac 2`). Lecture d'un `.wav`, sortie `-f null`.
- **Les débits :** 5.1 à 640 kb/s, stéréo à 192 kb/s.
- **Les fils :**
  - « 1 fil » : `-threads:a 1`, ce que le serveur passe quand il convertit aussi l'image ;
  - « auto » : son choix à lui, quand seul le son est converti ;
  - `libfdk_aac` n'a qu'un fil.
- **Le relevé :** `/usr/bin/time`, durée et processeur (utilisateur + système), 3 passes alternées. L'écart entre passes est de 0,02 s au plus, sauf le processeur d'« auto » (±0,1 s).

Durée · processeur, en secondes, pour 30 s :

| Son | Notre `aac`, 1 fil | Notre `aac`, auto | `libfdk_aac` | Processeur, 1 fil / fdk |
|---|---|---|---|---|
| Heart 5.1, 640 kb/s | 1,47 · 1,52 | 1,00-1,02 · 2,60-2,80 | 0,99-1,00 · 1,04-1,05 | **1,46×** |
| Interstellar 5.1, 640 kb/s | 1,42 · 1,47-1,48 | 0,98-1,02 · 2,80-2,90 | 0,81-0,83 · 0,86-0,88 | **1,70×** |
| Heart stéréo, 192 kb/s | 0,60-0,61 · 0,63 | 0,40-0,41 · 1,01-1,04 | 0,42 · 0,44 | **1,43×** |
| Interstellar stéréo, 192 kb/s | 0,52-0,53 · 0,54-0,55 | 0,36 · 0,91-0,93 | 0,40-0,41 · 0,42-0,43 | **1,26×** |

- **Sur 1 fil, l'écart n'a pas bougé depuis le 30-11** (Heart 5.1 : 1,47 s et 1,52 s de processeur, contre 1,47 et 1,62 alors). `libfdk_aac` va 1,26 à 1,70 fois moins cher selon le son. Interstellar en 5.1 est le pire cas : fdk y va plus vite que sur Heart, nous non.
- **En son seul (fils automatiques), nous finissons aussi vite que fdk en 5.1 et plus vite en stéréo**, mais avec 2,5 à 3,3 fois son processeur : les fils attendent en tournant (`0028`).
**Le profil sur le N100** (même nuit, 22:57-23:00). `perf` y est fermé au compte protoflix (`perf_event_paranoid = 4`), et il n'y a ni gdb ni valgrind.
- **L'outil :** un échantillonneur sans privilège, chargé par `LD_PRELOAD`. Chaque fil a sa minuterie de temps processeur (`CLOCK_THREAD_CPUTIME_ID`, 250 µs, signal au fil lui-même), et `SIGPROF` reste débloqué malgré le masque des fils de FFmpeg. Il relève l'adresse interrompue.
- **Le binaire :** le même FFmpeg, construit avec symboles (`ffmpeg_g`, portable, `debian:12-slim`, `build.sh`). Mêmes framemd5 que le paquet 1.2.0, mêmes durées.
- **Le relevé :** 3 passes par son, 1 fil, environ 1 000 échantillons par seconde.

| Fonction | Heart 5.1 | Interstellar 5.1 | Heart stéréo | Interstellar stéréo |
|---|---|---|---|---|
| `cost_pairs_avx2` (coût des paires, `0034`) | 31,5 % | 28,2 % | 26,3 % | 28,8 % |
| `nmr_trellis_fwd_avx2` (passe avant, `0025`) | 23,7 % | 31,4 % | 22,9 % | 22,4 % |
| `cost_small_c` (livres 1 à 6) | 7,5 % | 4,8 % | 9,8 % | 9,0 % |
| `ff_aac_quantize_bands_avx` | 4,0 % | 3,2 % | 4,2 % | 2,7 % |
| `nmr_curve_job` | 2,8 % | 3,2 % | 4,0 % | 3,5 % |
| `ff_abs_pow34_sse` | 3,0 % | 2,9 % | 2,8 % | 2,8 % |
| Psychoacoustique (3gpp + lame) | 5,9 % | 5,1 % | 5,0 % | 6,4 % |

- **Le treillis pèse 22 à 31 % sur le N100, contre 10 % sur le Ryzen du portable.** Le cœur Gracemont fait l'AVX2 en deux moitiés de 128 bits. La chaîne `min` puis mélange, d'un `k` au suivant, y coûte plus cher que la version à 4 voies.

**Le treillis en SSE sur le N100 : 5 à 9 % de moins, au bit près.**
- **L'essai :** un `ffmpeg_g` avec deux interrupteurs d'essai, qui gardent la version SSE de l'une ou l'autre fonction malgré l'AVX2 (variables d'environnement, jamais publiées). Même relevé que plus haut, 3 passes chacune.
- **Le contrôle :** `-cpuflags -avx2` sur tout l'encodeur donne la même chose.

| Son, 1 fil | AVX2 partout (1.2.0) | Paires en SSE | Treillis en SSE | Les deux en SSE |
|---|---|---|---|---|
| Heart 5.1 | 1,46-1,47 s | 1,46-1,47 s | **1,36 s** | 1,37 s |
| Interstellar 5.1 | 1,42-1,43 s | 1,42-1,43 s | **1,29-1,30 s** | 1,30 s |
| Heart stéréo | 0,60 s | 0,60-0,61 s | **0,57 s** | 0,57 s |
| Interstellar stéréo | 0,52 s | 0,52 s | **0,49 s** | 0,49 s |

- **Même framemd5 dans les quatre cas, pour chaque son :** les mêmes opérations par voie, dans le même ordre (le commentaire de `aacenc_trellis_protoflix.c` le montre).
- **Seul le treillis gagne.** Les paires vont aussi vite en AVX2 qu'en SSE.
- **Sur Zen, l'AVX2 reste nettement meilleur pour le treillis :** 3,6 fois le C, contre 1,4 en SSE (29-11). Le choix se fait donc par processeur.
- **Où en est l'écart avec fdk.** Après ce gain, il passe de 1,46× à 1,36× sur Heart 5.1, et de 1,70× à 1,55× sur Interstellar 5.1, en processeur sur 1 fil.
- **Ce qui reste :** le coût des paires (26-32 %) et le treillis, même en SSE. Il n'y a rien d'autre au-dessus de 10 %.

**La branche `claude/aac-treillis-sse-atom`** (commit `1e306bfd`, en attente du oui du propriétaire).
- **Ce qu'elle change :** sur un processeur Intel fait uniquement de petits cœurs, la passe avant prend `nmr_trellis_fwd_vec4` au lieu de la version AVX2. Le test est CPUID : la feuille 0x1A dit cœur Atom, et la feuille 7 dit que la puce n'est pas hybride (bit 15 de EDX). Ailleurs, rien ne change : Zen, cœurs Intel ordinaires, puces hybrides (un fil y passe d'un cœur à l'autre).
- **Le test :** sa construction contre le FFmpeg de la 1.2.0, même relevé (23:04).

| Son | 1.2.0, 1 fil | Branche, 1 fil | 1.2.0, auto (durée · processeur) | Branche, auto |
|---|---|---|---|---|
| Heart 5.1 | 1,45-1,46 s | 1,36-1,37 s | 1,00-1,02 · 2,55-2,61 s | 0,95-0,96 · 2,35-2,42 s |
| Interstellar 5.1 | 1,41-1,42 s | 1,28-1,29 s | 0,98-1,00 · 2,68-2,83 s | 0,89-0,92 · 2,24-2,57 s |
| Heart stéréo | 0,60 s | 0,56 s | 0,39 · 0,99-1,00 s | 0,38 · 0,90-0,94 s |
| Interstellar stéréo | 0,51 s | 0,48-0,49 s | 0,36 · 0,90-0,92 s | 0,33-0,34 · 0,83-0,85 s |

- **Mêmes framemd5 pour les quatre.** La clé du cache des paquets n'a pas à changer.
- **Les deux vecteurs de 4 de `0106` (`vec8`), essayés en SSE sur le N100, font moins bien que `vec4`** : Heart 5.1 1,40-1,41 s, Interstellar 5.1 1,34-1,35 s. La fenêtre plus large ajoute des tours de `k` qui ne lisent que la bordure.
- **`0106` s'applique toujours** sur le fichier modifié, avec un simple décalage de lignes.

#### N100 : l'AAC 20 % plus rapide, au bit près (tables, treillis par prédécesseur, `0108`, 2026-12-12, 00:00-00:26)

**La branche `claude/aac-cout-tables`**, fusionnée après la 1.3.0 avec l'accord du propriétaire : le gain arrive avec la version suivante. Trois changements, sur x86 seulement :

- **Le coût des livres par tables** (`aacenc_cost_protoflix.c`) : chaque paire ou groupe de quatre lit ses valeurs et ses bits d'un coup dans une table par livre. Huit ou seize coefficients avancent ensemble, en SSE4.1. Les livres 1 à 6, encore en C sur x86, en profitent aussi. Le niveau d'un échappement (livre 11) se tire de `scaled · Q34 + arrondi`. Les deux racines carrées ne servent plus que tout près d'un entier (2^-19 en relatif). La version AVX2 des paires est retirée : elle est plus lente sur le N100 comme sur le Ryzen 7 du portable.
- **La passe avant du treillis ne garde que les coûts** (`FWDROW`, `aacenc_trellis_protoflix.c`). Un seul chemin est relu à la fin : il recherche alors ses prédécesseurs lui-même. La boucle va donc sur les prédécesseurs, 14 par bande en moyenne, seize candidats à la fois. La boucle sur `k` faisait 27 tours, dont la moitié ne lisait que la bordure. L'AVX2 redevient le meilleur choix partout, et le test CPUID des petits cœurs Intel (1e306bfd) disparaît.
- **Les fils d'aide attendent 3 µs au lieu de 15 avant de dormir** (`0108`, x86 seulement ; les 15 µs ont été choisies sur le Pixel 6).

**Conditions.** N100 au repos (charge 0,5 à 0,9), FFmpeg 9.1, mêmes options de construction. Avant = `main` du 11-12 avec le treillis de 1e306bfd. Sons PCM de 30 s, 5.1 à 640 kb/s et stéréo à 192 kb/s, sortie `null`. Moyenne de 5 passes après une passe chaude. Durée · processeur, en secondes :

| Son | 1 fil, avant | 1 fil, après | Auto, avant | Auto, après |
|---|---|---|---|---|
| Heart 5.1 | 1,37 · 1,43 | **1,09 · 1,14** | 0,96 · 2,52 | **0,79 · 1,85** |
| Interstellar 5.1 | 1,27 · 1,32 | **1,03 · 1,07** | 0,88 · 2,57 | **0,75 · 1,74** |
| Heart stéréo | 0,56 · 0,58 | **0,44 · 0,46** | 0,37 · 0,95 | **0,32 · 0,68** |
| Interstellar stéréo | 0,50 · 0,52 | **0,40 · 0,42** | 0,34 · 0,88 | **0,30 · 0,62** |

- **Comme le serveur** (`-readrate 1.5 -readrate_initial_burst 60`, 90 s de Heart 5.1, son seul, 3 passes) : 8,64-8,89 → **6,64-6,68 s** de processeur, 24 % de moins, pour la même durée (20,9 et 20,7 s).
- **Face à `libfdk_aac`** (Jellyfin 8.1.3, 1 fil, mêmes sons, 3 passes à 00:04), en processeur : 1,06 s sur Heart 5.1, 0,83 sur Interstellar 5.1, 0,43 et 0,42 en stéréo. L'écart passe de 1,36× à **1,07×** sur Heart 5.1, et de 1,55× à **1,29×** sur Interstellar 5.1. En stéréo : 1,08× et 1,0×.
- **Ce que donne chaque étape** (processeur, 1 fil) : sur Heart 5.1, 1,43 s avant, 1,24 avec les tables, 1,14 avec le treillis ; sur Interstellar 5.1, 1,32, 1,18 et 1,07.
- **L'attente des fils** (Heart 5.1, avec les tables et l'ancien treillis, 4 fils) : 15 µs donnaient 0,85 · 2,42 s, 3 µs donnent 0,87 · 1,94 s.
- **Un treillis réel** (120 pris dans Heart 5.1, 32 bandes) : pas de 1, 3,84 µs en quatre voies, 2,61 avec l'AVX2 d'avant, **2,11** ; pas de 8, 2,37, 1,80 et **1,78**.

**Au bit près :**
- 3 millions de bandes aléatoires pour le coût et 200 000 treillis, égalités et candidats hors de portée compris : aucun écart. Rien non plus à `-fsanitize=address,undefined` sur les treillis.
- 52 réglages comparés à `main` par framemd5, chacun avec 1 et 4 fils : 104 sorties identiques, sur 49 138 trames par version. Cela couvre de 48 à 800 kb/s, `-q:a`, le mono, 44,1 et 22,05 kHz, les codeurs `twoloop` et `fast`, et des sons de synthèse (bruit fort et faible, sinus et impulsions, silence, saturation, six canaux).
- Même sortie aussi avec `-cpuflags` à 0, `sse2`, `ssse3` et `sse4.1`.
- Le son ne change pas : les paquets audio déjà en cache restent valables. La clé de construction de FFmpeg, elle, change avec ces fichiers : la prochaine version le reconstruit.

**Essayé sans garder :**
- **Mettre en mémoire les coûts déjà calculés** : sur 30 s de Heart 5.1, aucun des 9,7 millions d'appels ne répète un calcul.
- **La boucle sur `k` avec plusieurs vecteurs côte à côte** : deux fois plus rapide sur de grands treillis inventés (60 candidats), presque rien sur les vrais, qui en ont 14 par bande.

**Ce qui reste :** le coût des paires, environ un quart de l'encodeur, puis le treillis. `FWDROW` n'est pas lié au x86 : essayé en NEON le 2026-12-12, il remplace `0106`. Ses deux changements (vecteurs utiles seuls, chemin relu par quatre) restent à essayer sur x86.

#### Le même changement sur ARM : aucune différence (Pixel 6 Pro, 2026-12-12, 02:38-02:42)

**Conditions.** Pixel 6 Pro, Debian 13.8, charge 1,5 à 1,8 (services du téléphone), processeur non fixé. Avant = l'arm64 publié de la 1.3.0 (ac4129501bef8d12). Après = les fichiers AAC de `main` (a4f2e429 : coût, treillis, `0034`, puis `0106`, `0107` et `0108`), recompilés dans l'arbre d'essai arm64. Ce n'est pas une construction complète de `main`.

- **Au bit près :** 142 cas, 0 écart, 123 730 trames par version (`framemd5`). Cinq films, 20 s, en stéréo (48 à 320 kb/s) et en 5.1 (192 à 800 kb/s) ; mono, 44,1 et 22,05 kHz, `-q:a`, `twoloop`, `fast`, `-cpuflags 0` ; bruit fort et faible, sinus, silence, saturation. Chaque cas avec un fil et en automatique.
- **Durée :** Heart, 30 s, 5 passes alternées après une passe chaude. Durée · processeur, en secondes :

| Son | Avant | Après |
|---|---|---|
| 5.1 à 640 kb/s, 1 fil | 1,62 · 2,41 | 1,58 · 2,28 |
| 5.1 à 640 kb/s, auto | 1,17 · 3,78 | 1,20 · 3,85 |
| Stéréo à 192 kb/s, 1 fil | 0,68 · 1,05 | 0,69 · 1,04 |
| Stéréo à 192 kb/s, auto | 0,55 · 1,52 | 0,58 · 1,57 |

  Les écarts vont dans les deux sens et restent dans la dispersion des passes (jusqu'à 0,36 s de processeur) : ni gain ni perte visible.

#### N100 : le treillis de l'AAC, les deux idées de l'ARM sur x86 : 2 à 3 % de moins, au bit près (2026-12-12, 08:38-09:00 UTC)

**La branche `claude/aac-treillis-x86-2`.** La session ARM a amélioré la boucle sur les prédécesseurs (`0106`, cfcb37ce). Ses deux idées, reprises sur x86, et trois autres :
- ne calculer que les vecteurs de quatre qui portent un candidat (un à quatre), au lieu de toujours seize voies ;
- relire le chemin quatre prédécesseurs à la fois. Ici les minimums de chaque bande sont gardés : le premier prédécesseur dont la somme est égale au minimum est le bon ;
- copier les coûts d'un bloc au pas de 1, ne plus masquer les candidats hors de portée, et passer de huit à quatre voies.

`fwd_row` est une fonction ordinaire, compilée pour SSE2 et pour AVX2. Elle remplace la macro `FWDROW`.

**De vrais treillis** (N100 au repos, 194 treillis pris dans Heart et Interstellar 5.1 à 640 kb/s, 13 à 14 candidats par bande, plus court de 150 tours, en µs) :

| | Heart, pas de 1 | Heart, pas de 8 | Interstellar, pas de 1 | Interstellar, pas de 8 |
|---|---|---|---|---|
| `FWDROW` AVX2 (a4f2e429) | 2,92 | 2,07 | 1,97 | 1,90 |
| **`fwd_row` AVX2** | **2,16** | **1,73** | **1,49** | **1,60** |
| `FWDROW` SSE | 3,36 | 2,17 | 2,27 | 2,05 |
| `fwd_row` SSE | 2,33 | 1,88 | 1,61 | 1,79 |

**L'encodeur entier** (N100, 1 fil, sons PCM 16 bits de 30 s, sortie `null`, moyenne de 7 passes alternées après une passe chaude, FFmpeg réduit à l'AAC, GCC 12.2) : durée · processeur, en secondes.

| Son | Avant | Après |
|---|---|---|
| Heart 5.1, 640 kb/s | 1,089 · 1,124 | **1,059 · 1,097** |
| Interstellar 5.1, 640 kb/s | 0,979 · 1,014 | **0,950 · 0,984** |
| Heart stéréo, 192 kb/s | 0,451 · 0,471 | **0,441 · 0,463** |
| Interstellar stéréo, 192 kb/s | 0,390 · 0,404 | **0,380 · 0,397** |

- **Au bit près :** 200 000 treillis aléatoires sans écart ; 52 réglages avec 1 et 4 fils, 104 sorties identiques à `main` (49 110 trames par version) ; identiques aussi avec `-cpuflags` à 0, `sse2` et `-avx2`. Rien à `-fsanitize=address,undefined`.
- **Voies :** à code égal, quatre voies vont 3 à 11 % plus vite que huit sur le N100. Sur le Ryzen du portable, c'est l'inverse au pas de 1 (7 à 9 % de plus), mais quatre voies y restent plus rapides que `FWDROW` (variantes d'essai ; `fwd_row` n'y a pas été chronométré).
- **Non expliqué :** la variante d'essai, une macro, va encore 8 à 14 % plus vite que `fwd_row` sur le treillis seul. L'ordre des tests, l'entrelacement des deux tableaux et la relecture du chemin n'y changent rien. À l'échelle de l'encodeur, cela ferait environ 1 %.
- **Non fait :** la compilation complète par `build.sh`. `0106` et `0107` s'appliquent, avec un simple décalage de lignes.

#### N100 : disques mécaniques contre SSD, avec et sans lecture anticipée (ADR 0029, étape 3, 2026-12-11, 22:40-22:55)

**Conditions.**
- **Les supports :**
  - les deux disques WD10EZEX du collègue, 1 To en USB, montés en miroir (`md0`, RAID 1, ext4, `/srv/storage`) ;
  - le SSD SATA du système (AirDisk 512 Go).
- **Le serveur :** ProtoFlix de `main` du 11-12, le même que pour l'essai Plex, avec le FFmpeg 1.2.0. Il a reconnu le miroir comme disque lent.
- **Les films**, remuxés en 10 min (5 tours de l'extrait) et copiés à l'identique sur les deux supports :
  - Heart 4K HEVC, 1,19 Go, 15,6 Mb/s ;
  - Parfaits 1080p H.264, 547 Mo ;
  - Forrest 4K HDR10, 282 Mo.
- **Avant chaque scénario :** le cache de fichiers vidé pour ces films (`posix_fadvise DONTNEED`), puis la machine au repos.
- **Le lecteur simulé :** lecture directe (profil `androidtv@1`, `http_range`), requêtes de 2 Mio. Il lit au débit moyen du film et garde 30 s d'avance. Un saut au milieu du film (55 % du fichier) à mi-parcours.
- **La conversion :** H.264 1080p pour le web, mesurée de la requête au premier morceau, puis à 30 s prêtes.
- **La lecture anticipée :** par défaut (256 Mio) dans la série « avec », arrêtée (`PROTOFLIX_READAHEAD_MIB=0`) dans la série « sans ».
- **Les disques n'ont jamais dormi :** sans root, impossible de les endormir, et le miroir du collègue les garde actifs.

| Scénario | Miroir de disques, avec | Miroir, sans | SSD, avec | SSD, sans |
|---|---|---|---|---|
| Un lecteur, Heart : démarrage | 0,059 s | 0,063 s | 0,034 s | 0,036 s |
| Un lecteur, Heart : saut au milieu | 0,113 s | 0,081 s | 0,027 s | 0,029 s |
| Un lecteur : requête de 2 Mio, médiane · 95 % · pire | 0,018 · 0,022 · 0,081 s | 0,019 · 0,022 · 0,051 s | 0,011 · 0,016 · 0,051 s | 0,011 · 0,016 · 0,020 s |
| Trois lecteurs ensemble (Heart, Parfaits, Forrest) : démarrage | 0,063-0,086 s | 0,031-0,075 s | — | — |
| Trois lecteurs : saut | 0,058-0,088 s | 0,057-0,067 s | — | — |
| Trois lecteurs : requête, 95 % · pire | 0,023-0,044 · 0,055-0,070 s | 0,022-0,024 · 0,043-0,057 s | — | — |
| Conversion seule, Heart : premier morceau · 30 s prêtes | 0,311 · 3,80 s | 0,311 · 3,79 s | 0,280 · 3,76 s | 0,268 · 3,76 s |
| Conversion pendant deux lecteurs du miroir | 0,288 · 3,78 s | (non fait) | — | — |
| Deux lecteurs pendant la conversion : saut · pire requête | 0,062-0,066 · 0,041-0,043 s | (non fait) | — | — |

- **Disques éveillés, le miroir ne gêne personne.** Le démarrage et les sauts restent sous 0,12 s, trois lecteurs ensemble aussi, et la conversion attend 0,03 s de plus que sur le SSD. Le goulot de la conversion est l'encodage, pas la lecture.
- **La lecture anticipée ne change rien de mesurable ici.** Les écarts entre « avec » et « sans » sont du bruit d'une seule série. Un miroir de deux disques lit en parallèle, et 3 lecteurs plus une conversion restent loin de ses 150 à 250 Mo/s.
- **Ce banc ne dit rien du disque endormi, le cas qui justifiait le tampon sur SSD** (ADR 0029 : plusieurs secondes de réveil). Arrêté après une série de chaque, à la demande du propriétaire : sans disque endormi, répéter n'apprenait rien de plus.
- **Les arrêts de lecture du lecteur simulé ne sont pas retenus :** il en compte un au remplissage de départ dans chaque essai, SSD compris.
- **À mesurer ailleurs :**
  - un disque seul et endormi, sur une machine où l'on a root (`hdparm -y`) ;
  - beaucoup plus de lecteurs ensemble.

## Reste à faire

- Les suites du lot 1 de la V2 (plus haut), puis les lots suivants de `PLAN-V2.md`.
- Faire tourner `watch.sh` régulièrement, et tenir les 7 jours de l'ADR 0041 quand elle signale quelque chose.
- Mesurer sur d'autres processeurs : le N100 est fait (plus haut). Restent le Ryzen 7840HS (avec sa Radeon 780M en VA-API et en Vulkan) et le Ryzen 9 9000 X3D d'un collègue, et un Intel de 12e génération ou après.
- Le débit pur (t30) face à Jellyfin sur le processeur seul et la RTX : expliqué (CRF 15 plafonné contre CRF 23, `p4` contre `p1`, plus haut). La suite est dans `PLAN-V2.md` (E-1, E-4, D3).
- Applications TV et mobile : demander la prévision du plan à l'ouverture d'une page, pour réveiller la carte comme le site.
- Plusieurs cartes : mesurer une vraie TV HDR qui convertit pendant que l'iGPU est plein. Mesurer aussi une machine qui a deux cartes Nvidia, et une carte AMD à mémoire propre.
- Windows (section du 2026-12-06) :
  - une chaîne AMF dans le serveur pour les iGPU et cartes AMD (avec `color_profile` posé), et des tons HDR pour elle ;
  - confirmer sur de vrais films que la GTX 1080 tient 7 conversions en p3 avant de relever `nvidiaEncodesFor` ;
  - les engins qui survivent au serveur sous Windows : un Job Object (`KILL_ON_JOB_CLOSE`) ferait ce que `Pdeathsig` fait sous Linux ;
  - signaler en amont l'échec de `scale_d3d11` (texture 80070057) ;
  - les registres ymm rangés sur la pile par gcc pour mingw dans `tonemap_rows_avx2` (−9 % avec clang sur le filtre seul) ;
  - mesurer sur une vraie installation Linux de la tour, pas dans WSL 2.
- Banc rapide des modes d'énergie (section du 2026-12-06) :
  - lire les watts au repos une fois la carte redescendue, pas juste après la détection (1080 : 60 W lus, 19 W au vrai repos) ;
  - comprendre la Vega à 1 conversion 4K avec le motif sur le portable, avec une construction qui a Vulkan ;
  - la détection du portable atteint son délai de 45 s : les tons CUDA ne sont pas détectés avec `ffmpeg-93` ;
  - `nvidiaChain` ne lit pas le nom ni la mémoire de la RTX avec le pilote 620 (« Nvidia », budget 0) ;
  - décider d'un débit d'échantillon tiré de la bibliothèque plutôt que 40 Mb/s fixes ;
  - mesurer le coût par film, le verdict de partage et le budget d'éco sur la tour (le N100 et le portable sont faits : sections du 2026-12-10) ;
  - ~~le banc interrompu par une lecture ne le dit pas dans le journal (N100, 2026-12-10)~~ : il attendait en silence dans `waitIdle`, la lecture étant arrivée pendant la fabrication des échantillons ; il le dit depuis fe5ac923.
- ~~Le repli sur le processeur, quand une carte échoue au démarrage d'une conversion, échoue à son tour : son dossier a disparu (« chdir … no such file or directory »). Vu une fois pendant ces mesures.~~ Corrigé sur main (c2b5307b) : une course entre le nettoyage d'une lecture arrêtée ou remplacée et le repli ; le dossier est recréé, et une lecture qui n'est plus la sienne reçoit 409 au lieu de 502.


## Le Pixel 6 sur le FFmpeg du paquet officiel (2026-12-10)

Le Pixel 6 a été installé par le paquet `protoflix_1.2.0-dev.143_arm64.deb`. Il utilise donc `/usr/lib/protoflix/ffmpeg` (9.1-protoflix) au lieu du FFmpeg de l'essai, dans `/opt`.

**La chaîne gs101 détectée au démarrage est identique avant et après :** `decode_h264, decode_hevc, decode_hevc10, card_tones, encode_hevc`, 3 conversions à la fois, mappage de tons pour HDR10, HLG et Dolby Vision. Le FFmpeg du paquet a tous les encodeurs, décodeurs et filtres de l'ancien, plus 5 filtres pour les cartes (cuda, vulkan, vaapi).

**Essai de conversion,** lancé à la main avec `nice 15` pendant que le serveur tournait :
- source : 10 s d'*Avatar Fire and Ash*, 2160p HDR10/DV, à partir de 600 s ;
- chaîne : `hevc_v4l2m2m` → `scale_g2d` 1920 px avec mappage de tons `bt2390` → `h264_v4l2m2m` à 6 Mb/s ;
- résultat : 240 images à 77 i/s (×3,18). Le G2D met 3,87 ms par image (5,33 ms avec l'ioctl), et le passage HDR10 → SDR se fait par son bloc HDR ;
- aucune copie : 241 images en expbuf, 0 en swscale, et 240 images importées en dma-buf par l'encodeur.

## Les unités systemd du paquet et un disque mécanique (2026-12-11)

Audit V1, 10.1 et 3.8. Paquet officiel `protoflix_1.2.0_amd64.deb`, installé sur deux bancs puis retiré.

### Le FFmpeg du paquet sous `MemoryDenyWriteExecute`

Chaque chaîne a été lancée par `systemd-run`, avec les règles de l'unité : compte sans droits, `NoNewPrivileges`, `SystemCallFilter=@system-service`, `DevicePolicy=closed` et les `DeviceAllow` de l'unité. Une fois avec la règle, une fois sans. Les entrées sont des mires de 2 s en 1080p, SDR ou PQ BT.2020 en P010.

| Machine | Chaîne | Sans la règle | Avec la règle |
|---|---|---|---|
| Zetta (i5-2450M, i965) | VAAPI `scale_vaapi` | marche | marche |
| Zetta | Vulkan sur le processeur (lavapipe), `scale_vulkan` | marche, 39 i/s | **échoue** (code 255) |
| Portable (RTX 3050, pilote 620.73.04) | `h264_nvenc` | marche | marche |
| Portable | NVDEC → `scale_cuda` → NVENC | marche | marche |
| Portable | `tonemap_protoflix_cuda` | marche | marche |
| Portable | Vulkan Nvidia, `scale_vulkan` | marche | marche |
| Portable | `tonemap_protoflix_vulkan` | marche | marche |

Le serveur n'ouvre jamais lavapipe : son Vulkan est toujours celui d'une carte (`vulkan=…@dr`, et `VK_LOADER_DRIVERS_SELECT=*intel*` sur Intel). Au démarrage du paquet sur Zetta, la chaîne trouvée est la même avec ou sans la règle (`vaapi:/dev/dri/renderD128`).

**La carte Nvidia était fermée par l'unité.** Avec la liste de l'unité 1.2.0 (`char-nvidia-frontend`, `char-nvidia-uvm`, `char-drm`), NVENC et CUDA échouaient, avec ou sans la règle. En cause, le pilote 620, qui nomme la carte `nvidia` dans `/proc/devices` et non plus `nvidia-frontend`. Le paquet 1.2.0 installé sur le portable ne trouvait que la carte AMD. Avec `DeviceAllow=char-nvidia rw` en complément, il trouve la chaîne `nvidia`, tons CUDA compris (`tone_filter_cuda: true`), avec `MemoryDenyWriteExecute=yes`. Les deux unités (serveur, worker) ouvrent maintenant les deux noms.

`ProtectProc=invisible` en complément sur Zetta : le démarrage, les chaînes, les modules dans leur cgroup et un scan complet se passent sans souci. Il n'est pas mis dans l'unité, faute d'une conversion réelle mesurée avec.

### Écrire dans une bibliothèque sous `ProtectSystem=strict`

Zetta, bibliothèques sur `/srv/data` (disque mécanique), sans `ReadWritePaths=`.

| Action | 1.2.0 | Corrigé |
|---|---|---|
| Supprimer un film du disque | 500 « Internal server error » | 409 `library_read_only`, chemin au journal |
| Annoncer un envoi vers la bibliothèque | 409 `library_offline` (« aucun dossier n'est en ligne ») | 409 `library_read_only` |
| Ranger un envoi reçu (arrivée ouverte, bibliothèque fermée) | 8 essais, puis « erreur du serveur » | échec `library_read_only`, sans nouvel essai |
| Supprimer, avec `ReadWritePaths=` et le dossier au compte `protoflix` | — | 204, fichier effacé |

### Disque mécanique : réconciliation, inotify et aide SMART

Zetta, Debian 13, paquet 1.2.0. La bibliothèque d'essai compte 300 films, 1 200 épisodes et 5 000 pistes FLAC : 6 502 fichiers dans 1 055 dossiers, 487 Mo. Elle est sur `sdb`, un ST1000LM049 de 1 To, ordonnanceur mq-deadline. La base est sur l'autre disque. Lectures comptées dans `/proc/diskstats`, cache vidé par `drop_caches` pour le froid.

| Cas | Durée | Lectures de `sdb` |
|---|---|---|
| Réconciliation complète des 3 bibliothèques, cache chaud | 0,86 s (scans : 16, 61 et 25 ms) | 0 |
| La même, cache froid | 1,38 s (519, 386 et 95 ms) | 1 057, 4,2 Mio |
| La même, disque endormi (`hdparm -y`) | 3,40 s (le premier scan : 2,2 s, dont la mise en route) | 1 092, 6,0 Mio |
| Un fichier ajouté, cache chaud | scan fini 23,7 s après (20 s de calme attendus), 126 ms | 5, 56 Kio |
| Un fichier ajouté, cache froid | 24,5 s après, scan de 1,1 s | 641, 4,0 Mio |
| Un fichier ajouté, suivi pendant 4 min à froid | 2 scans de toute la source : 592 ms, puis 403 ms 2 min 30 plus tard | 641 en tout, 4,1 Mio : le second est dans le cache |

Une lecture par dossier à froid, environ 1,2 ms chacune ici. Une source de 15 000 dossiers prendrait de l'ordre de 15 à 20 s à froid (extrapolé, pas mesuré). La réconciliation quotidienne réveille le disque une fois par jour.

**L'aide SMART (`deploy/smart`, facultative) réveillait le disque.** `smartctl -x` sur un disque en veille le remet en route ; l'aide passe chaque heure. Avec `-n standby,0`, le disque reste en veille : passage en 2,1 s, `standby` juste après, et le rapport précédent est gardé et touché, pour que le gardien ne le dise pas périmé.

**Elle faisait aussi lever de fausses alertes.** Chaque commande passée au disque par `smartctl` ou `hdparm` compte dans `device/ioerr_cnt` : +2 ou +3 par `smartctl -x`, +1 par `hdparm -C`. Le gardien lit ce compteur et a levé « nouvelles erreurs d'E/S » sur les deux disques de Zetta. L'aide écrit maintenant ce qu'elle a coûté (`<disque>.ioerr-own`, pour ce démarrage), et le gardien le retire. Essai : un passage de l'aide, disque éveillé, et le compteur vu par le gardien reste à 502, sans nouvelle alerte.

## ARM : le Pixel 6 Pro en banc (2026-12-11)

**Le banc.** Pixel 6 Pro (`ssh p6pro`), même puce et même Debian 13 que le Pixel 6 (noyau 7.0.6-1-gs101), 8 cœurs : 4 A55, 2 A76, 2 X1. Fréquences plafonnées par le service thermique de Pixel Server, comme sur le Pixel 6 : X1 1,83 GHz, A76 2,0 GHz, A55 1,4 GHz, gouverneur `schedutil`. Au repos, 98 % inactif : les services de la maison de l'appareil (compteur électrique, agent) prennent environ 2 %. Tout est dans `/root/pf-banc` :
- `ffmpeg-1.2.0/` : le FFmpeg arm64 du paquet 1.2.0 (clé 016b31fedddd06d7), avec `libva.so.2` et `libva-drm.so.2` de Debian 13 copiées dans `syslib/` (le Pixel 6 Pro n'a pas `libva2`, et rien n'est installé dans le système) ;
- `films/` : les six extraits du banc (Forrest, Heart, Interstellar, L'Odyssée HDR10 et DV8, Les Parfaits), mêmes SHA-256 que sur le portable ;
- `head/` et les variantes d'essai : le `ffmpeg_g` d'une construction faite comme celle du paquet (`build.sh` dans `debian:12-slim`, GCC 12, croisée vers arm64, sur le portable, conteneur `pf-arm-build`), avec ses symboles. Le binaire du paquet n'en a pas.
- `outils/ab.sh` : passes alternées, chacune lancée quand toutes les zones thermiques sont sous un seuil ; durée et processeur (`task-clock`) par passe, puis médianes.

**La chaîne que choisit le serveur** (`banc_test.go`, `BANC_ARGS=1`, 1080p, FFmpeg du paquet). La puce est trouvée (`gs101`, `h264_v4l2m2m`, trois encodages à la fois). Tous les extraits 4K passent par le MFC, le G2D et l'encodeur du MFC : Forrest 5,42 fois le temps réel, Heart 4,99, Interstellar 4,05, L'Odyssée DV8 4,01, L'Odyssée HDR10 4,72. Les Parfaits ne sont pas convertis (son seul). Avec `BANC_CPU=1` (processeur seul, comme un serveur ARM sans puce vidéo), Forrest descend à 720p (`zscale` 1280×534, `tonemap_protoflix`, x264) et tient 1,38 fois le temps réel.

### Où part le processeur, chaîne de la puce

Interstellar, 30 s, commande exacte du serveur : 7,6 s de durée, **13,3 s de processeur** (8,6 s user, 4,6 s système). Par fil (`perf stat --per-thread`) :

| Fil | Processeur pour 30 s |
|---|---|
| encodeur AAC 5.1 640k | 4,89 s |
| décodeur DTS-HD MA | 2,94 s |
| filtres (`scale_g2d`) | 2,74 s |
| décodeur MFC | 1,27 s |
| encodeur MFC | 0,64 s |
| filtre du son | 0,49 s |
| démultiplexeur | 0,20 s |

Profil (`perf record -e task-clock`, tous les cœurs ; un premier profil sur l'événement `cycles` ne voyait que les A55) :
- **AAC, 30 %** : `quantize_and_encode_band_cost_ESC` 9,4 %, `nmr_trellis_fwd_vec4` 9,2 %, `cost_small_c` 2,5 %, `UPAIR` 2,1 %, courbes 1,5 %, psychoacoustique 1,3 %.
- **DTS-HD MA, 21 %** (tout en C, en virgule fixe) : `synth_filter_fixed` 4,8 %, `ff_dca_xll_filter_frame` 4,5 %, `imdct_half_32` 4,5 %, `get_rice_array` 4,2 %, `parse_frame_data` 1,8 %.
- **Caches, dans le noyau, 24 %** : `__pi_dcache_clean_poc` sur le fil des filtres 15,3 %, sur le décodeur 3,3 %, sur l'encodeur 2,7 %, et `__pi_dcache_inval_poc` 2,8 %. Le gros vient de `mfc_dec_qbuf` : chaque image rendue au décodeur, un tampon 4K P010 de 12 Mo, est nettoyée du cache ligne par ligne, alors que le processeur n'y a jamais écrit (seul le G2D la lit). Le reste vient du G2D, qui projette et rend les dma-buf à chaque image. V4L2 permet de sauter ce nettoyage (`V4L2_BUF_FLAG_NO_CACHE_CLEAN`), mais le pilote MFC ne l'accepte pas : `REQBUFS` annonce les capacités 0x15 (décodeur) et 0x17 (encodeur), sans `V4L2_BUF_CAP_SUPPORTS_MMAP_CACHE_HINTS`. C'est donc au noyau de Pixel Server qu'il faudrait toucher, pas à notre FFmpeg. Le Jellyfin du Pixel paie le même prix. Fait depuis, avec `0101` : voir « Pixel : les caches du noyau dans la chaîne de la puce » plus bas.

Les fils du son coûtent plus dans la chaîne que seuls : l'AAC 5.1 prend 1,66 s sur un X1, 10,2 s sur un A55, et le planificateur le pose souvent sur les petits cœurs quand la chaîne est légère.

### Où part le processeur, chaîne du processeur seul

Forrest, 20 s, 4K HDR10 vers 720p (`zscale`, `tonemap_protoflix dynamic=1`, x264 superfast, décodeur à 4 fils), `task-clock`, tous les cœurs :
- **décodage HEVC 10 bits, environ 55 %** : compensation de mouvement NEON de `0050` (`uni_qpel_hv_10` 4,7 %, `put_qpel_hv_10` 3,9 %, `bi_qpel_hv_10` 3,7 %, `uni_epel_hv_10` 3,1 %...), `ff_prefetch_aarch64` 2,1 %, **forces de bord 1,43 %, `ff_hevc_hls_filter` 0,65 %**, SAO 2 %, CABAC et résidus 1,8 % ;
- **`tonemap_rows_neon` 9,2 %** ;
- **zimg 10,7 %** : 4K vers 1280 est un rapport 1/3, que la moitié exacte de `0070`/`0099` ne couvre pas ;
- x264 environ 15 %, libc 4,9 %, noyau 2 %.

**Gains attendus, d'après ces profils :**

| Point | Où il compte | Part mesurée | Gain possible |
|---|---|---|---|
| Caches du MFC et du G2D (noyau) | chaîne de la puce | 24 % | jusqu'à un quart du processeur, hors de notre FFmpeg |
| DTS en virgule fixe, NEON | films DTS-HD MA, toutes chaînes | 21 % | la moitié de ce poste, au bit près (entiers) |
| AAC : échappement et treillis | toutes les conversions du son | 19 % | SON-2, au bit près |
| zimg au rapport 1/3 | processeur seul, 4K vers 720p | 10,7 % | F-2, « rapport 1/3 » |
| NEON fp16 des tons | DV5, HLG ; HDR10 sans puce | 9,2 % | une partie, sans être au bit près de x86 |
| DEC-4 (forces de bord, `hls_filter`) | processeur seul | 2,1 % | 1 % au mieux |
| SON-3 (vectoriseur sur l'AAC) | son | — | mesuré ci-dessous : moins de 1 % |

### SON-3 : le vectoriseur sur l'AAC, écarté

L'essai : `-ftree-vectorize` ajouté, sur arm64 seulement, aux options des objets de l'encodeur AAC (`aacenc`, `aaccoder`, `aacpsy`, `aacencdsp`, nos deux fichiers, `aacenc_is`, `aacenc_tns`, `psymodel`). Il passe après le `-fno-tree-vectorize` de `configure`, et c'est le dernier qui compte.

**Même son à l'octet** : `framemd5` identiques dans les 9 cas (Heart 5.1 640k, Interstellar 5.1 640k, Heart stéréo 192k ; 1 fil, 2 fils, automatique).

**Vitesse**, 30 s de son décodé d'avance (PCM flottant), un fil, 3 passes alternées, chacune lancée sous 48 °C, médianes, durée / processeur :

| | sans | avec | écart |
|---|---|---|---|
| Heart 5.1 640k, un X1 | 1,664 / 1,656 s | 1,657 / 1,649 s | −0,4 % |
| Heart 5.1 640k, un A55 | 10,247 / 10,237 s | 10,158 / 10,146 s | −0,9 % |
| Heart stéréo 192k, un X1 | 0,649 / 0,644 s | 0,644 / 0,641 s | −0,5 % |
| Interstellar 5.1 640k, un X1 | 1,568 / 1,561 s | 1,560 / 1,553 s | −0,5 % |

**Écarté.** Le −3 % de novembre précédait le NEON de `0031` et du treillis : ce que le vectoriseur savait faire est déjà fait à la main. Moins de 1 % ne vaut pas un correctif de plus ni une nouvelle clé du cache des paquets.

### `0081` : le DTS en virgule fixe en NEON (2026-12-11)

Le décodeur DTS prend la virgule fixe pour le DTS-HD Master Audio (XLL, sans perte), courant dans les films 4K. Ses deux fonctions de calcul sont en C sur ARM : la synthèse QMF (`synth_filter_fixed`) et l'IMDCT à 32 bandes (`imdct_half_32`). FFmpeg n'a de NEON que pour la synthèse en flottants.

**`patches/0081`** : les deux en intrinsèques NEON (`libavcodec/aarch64/synth_filter_fixed_neon.c`, `libavcodec/aarch64/dcadct_neon.c`), branchés dans `ff_synth_filter_init_aarch64` et `ff_dcadct_init`. Quatre voies ; chaque produit 32 × 32 → 64 bits par `smull`/`smlal`, arrondi par `rshrn` comme `norm21`, `norm23` et `mul23`, sommes d'entiers dans les mêmes types que le C. Des entiers : l'ordre des sommes ne change rien. Les variantes à 64 bandes (96 kHz) restent en C.

**Au bit près :**
- essais au hasard contre le C de FFmpeg 9.1 (sur le Pixel 6 Pro, GCC 14) : 1 000 000 d'appels de la synthèse (tous les décalages du tampon, fenêtres jusqu'à 30 bits, échantillons jusqu'à 24 bits, valeurs extrêmes une fois sur huit), 3 000 000 de l'IMDCT, **aucun écart** ;
- `framemd5` du son entier de l'extrait d'Interstellar (DTS-HD MA 5.1, 24 bits, 2 min) : identiques en 1 fil, en fils automatiques, avec `-core_only 1`, et avec le cœur forcé en virgule fixe (`-flags bitexact -core_only 1`).

**Vitesse**, construction comme le paquet (GCC 12, croisée), décodage seul de 60 s d'Interstellar, un cœur, 3 passes alternées sous 48 °C, médianes, durée / processeur :

| | 9.1 | + synthèse | + synthèse et IMDCT (`0081`) |
|---|---|---|---|
| un X1 | 1,148 / 1,140 s | 1,029 / 1,024 s (−10,4 %) | **0,892 / 0,888 s (−22,3 %)** |
| un A55 | 4,462 / 4,454 s | 4,126 / 4,116 s (−7,5 %) | **3,598 / 3,580 s (−19,4 %)** |

**Sur la chaîne de la puce** (Interstellar, 30 s, commande exacte du serveur, les 8 cœurs, 3 passes alternées) : 7,67 s et 13,60 s de processeur avant, 7,66 s et **12,86 s** après : **−0,74 s de processeur (−5,4 %)**, durée inchangée (le MFC la fixe).

**Ce qui reste du DTS** (profil sur un X1, après `0081`) : `get_rice_array` 32 % (lecture des codes de Rice, bit par bit), `ff_dca_xll_filter_frame` 13 % (surtout la prédiction adaptative inverse, récursive : chaque échantillon attend le précédent), `parse_frame_data` 8 %, synthèse et IMDCT NEON 6 % chacune.

`engine/ffmpeg` change : nouvelle clé du cache des paquets. Le correctif ne touche que l'arm64 (`ARCH_AARCH64`).

### DEC-4, NEON fp16 des tons, 0070 : chiffrés sur le Pixel 6 Pro, écartés pour l'instant (2026-12-11)

**DEC-4 (forces de bord et `hls_filter` en NEON).** Décodage HEVC seul, réglages du serveur (`-threads 4 -thread_type slice -skip_loop_filter noref`), 10 s, profil `task-clock` sur les 8 cœurs :

| | forces de bord (+ `boundary_strength`) | `ff_hevc_hls_filter` | ensemble |
|---|---|---|---|
| Forrest, HEVC 10 bits | 2,44 % + 0,39 % | 1,25 % | 4,1 % |
| Heart, HEVC 8 bits | 5,88 % + 0,63 % | 2,40 % | 8,9 % |
| chaîne processeur seul (Forrest → 720p, ci-dessus) | 1,43 % | 0,65 % | 2,1 % |
| chaîne de la puce du Pixel | — | — | 0 (le MFC décode) |

Le temps des forces de bord est réparti sur les deux boucles de bord (lignes 796-812 et 837-853 de `hevc/filter.c`) : pour chaque segment de 4 pixels, deux `MvField` de 12 octets, deux octets de `cbf_luma`, trois comparaisons et des branches. Le bord du haut lit des structures contiguës et se vectoriserait (décision pour 4 segments, repli scalaire sur `boundary_strength`) ; celui de gauche lit à un pas de `min_pu_width`, sans gain à attendre du NEON. Gain plafond estimé : la moitié du bord du haut, environ 1,5 % du décodage 8 bits, 0,5 % de la chaîne processeur, rien sur le Pixel. **Écarté pour l'instant** ; à reprendre pour un serveur ARM qui décode lui-même du HEVC 8 bits (Raspberry Pi 5, RK3588 sans son décodeur).

**NEON en fp16 pour nos tons.** `tonemap_rows_neon` fait 9,2 % de la chaîne processeur seul, et rien sur la chaîne de la puce, où le G2D fait les tons du HDR10 ; notre filtre n'y sert qu'au DV5 et au HLG. Le fp16 n'accélérerait que l'arithmétique (matrice, courbe, gamma), pas les lectures de tables, une voie à la fois, qui en font une grande part sur x86 comme sur ARM. Surtout, il casserait l'égalité au bit près avec x86 que nos tons gardent aujourd'hui sur toutes les machines. **Écarté** : gain plafond de l'ordre de 3 % de la chaîne processeur seul, pour une perte d'exactitude.

**0070 en NEON** : déjà fait par `0099` (la moitié exacte de `zscale` en NEON, au bit près). Ce qui reste sur ARM est l'autre rapport : 4K vers 720p (1/3), que le serveur choisit sur un processeur lent, passe par zimg, **10,7 % de la chaîne processeur seul** (Forrest → 1280×534). C'est F-2, « rapport 1/3 », le plus gros gain restant sur un serveur ARM sans puce vidéo.

### L'AV1 du Pixel sur le bloc BigOcean (`av1_bigocean`, 2026-12-11)

`0013` construit depuis octobre le décodeur `av1_bigocean` (le bloc AV1 du Tensor G1, par le démon `p6-av1d` de Pixel Server), mais le serveur ne s'en servait pas : sur le Pixel, l'AV1 passait entièrement par le processeur (dav1d, `zscale`, nos tons, puis l'encodeur du MFC). Le Jellyfin du Pixel 6, lui, le prend déjà (son enveloppe `jellyfin-ffmpeg`).

**Le banc.** Le paquet `pixel-server-bigocean-gs101` 0.2.1 est installé sur le Pixel 6 Pro (accord du propriétaire), avec les pièces d'Android extraites sur le Pixel 6 (`oriole BP3A.250905.014`, `libbo_av1.so` reconnue) : le Pixel 6 Pro n'a plus Android pour les extraire. Aucun extrait du banc n'est en AV1 : 30 s de Forrest (à partir de 60 s) encodées en AV1 Main 10 bits HDR10 par SVT-AV1 2.3 (preset 8, CRF 30), 3840×1604, 720 images, AAC copié.

**Les mêmes images que dav1d** : `framemd5` en P010 identiques, `av1_bigocean` sans repli (`-bigocean_repli 0`, la session est dans le journal du démon) contre `libdav1d`, deux passes.

**Le serveur** (`hardware.go`) :
- au démarrage, sur la puce gs101, l'échantillon AV1 du serveur (`av1Sample`) est décodé par `av1_bigocean -bigocean_repli 0` : il réussit si le démon répond au compte qui lance FFmpeg, et échoue sinon (« BigOcean indisponible ») ;
- s'il réussit, la puce « décode » aussi l'AV1 Main 4:2:0 en 8 et 10 bits jusqu'à 4096×2304, comme l'enveloppe de Pixel Server ; la chaîne devient celle du HEVC : `av1_bigocean`, `scale_g2d` (tons BT.2390 du G2D pour le HDR10), encodeur du MFC ;
- `-bigocean_cpu 0` quand le G2D est le premier filtre (pas de désentrelacement ni de tons au processeur) : les images vont au G2D sans invalidation des caches pour le processeur.

**Mesure**, Pixel 6 Pro, 30 s, la chaîne d'avant et la nouvelle, mêmes débits, 3 passes alternées, chacune sous 48 °C, durée / processeur :

| | passe 1 | passe 2 | passe 3 | médiane |
|---|---|---|---|---|
| avant : dav1d, `zscale`, `tonemap_protoflix`, MFC | 18,72 / 72,17 s | 18,51 / 71,37 s | 18,71 / 71,78 s | 18,71 / 71,78 s |
| après : BigOcean, G2D, MFC | 6,05 / 4,69 s | 6,19 / 4,66 s | 6,20 / 4,71 s | **6,19 / 4,69 s** |

**−67 % de durée (1,6 → 4,8 fois le temps réel), −93 % de processeur.** Le banc du serveur (`banc_test.go`) donne 19,1 s avant et 5,8 s après pour le même extrait.

**Trois conversions 4K à la fois** : le démon en sert deux (budget de 8 unités, 4 par flux 4K) ; il refuse la troisième (`EBUSY`), qui part avec libdav1d dans le même décodeur, puis revient au bloc à une image clé dès qu'il se libère. Les trois vont au bout, 720 images chacune : 9,0, 9,0 et 15,4 s.

Pas de changement dans `engine/ffmpeg` (le décodeur était déjà construit) : la clé du cache des paquets ne bouge pas pour ce point.

### Pixel : notre courbe NEON face à la BT.2390 du G2D, le coût (2026-12-11)

La question du plan (Q-4, « Pixel 6 ») : faire les tons du HDR10 par notre filtre sur les cœurs ARM, à la place de la BT.2390 du G2D. Pixel 6 Pro, FFmpeg du paquet 1.2.0, Interstellar 4K HDR10, 30 s, décodage MFC, réduction en 1080p par le G2D, encodeur MFC au débit du serveur, sans le son. 3 passes alternées, chacune sous 48 °C, durée / processeur :

| Tons | passes | médiane |
|---|---|---|
| G2D, `tonemap=bt2390` (la chaîne du serveur) | 7,70 / 5,14 · 7,76 / 5,24 · 7,74 / 5,20 s | **7,74 / 5,20 s** |
| `tonemap_protoflix dynamic=1` (G2D en P010, puis NEON) | 13,04 / 56,67 · 13,32 / 57,36 · 12,99 / 55,21 s | 13,04 / 56,67 s |
| `tonemap_protoflix`, pic fixe | 12,57 / 50,90 · 12,59 / 50,74 · 12,31 / 49,71 s | 12,57 / 50,74 s |

Notre courbe coûte **11 fois plus de processeur** (environ 1,9 cœur plein pendant la lecture) et ramène la chaîne de 3,9 à 2,3 fois le temps réel. Le Pixel en sert trois à la fois avec le G2D ; avec notre courbe, deux au plus, et rien d'autre à côté. Le jugement à l'œil de Q-4 (2026-12-01 : différences minimes entre Hable et BT.2390) ne justifie pas ce prix. **Recommandation : garder la BT.2390 du G2D sur le Pixel** ; notre filtre y reste pour ce que le G2D ne sait pas faire (DV5, HLG, pic de chaque scène).

### Pixel : les caches du noyau dans la chaîne de la puce, `0101` et `exynos_mfc` (2026-12-11)

**La question** : les 24 % de processeur que la chaîne de la puce passe dans le noyau, à nettoyer et invalider les caches (profil plus haut). D'où vient ce temps, et que peut-on retirer ? Pixel 6 Pro, noyau 7.0.6-1-gs101 (révision 25), Interstellar 4K HDR10, 30 s, décodage MFC, réduction en 1080p et BT.2390 par le G2D, encodeur MFC au débit du serveur.

**Où, précisément** (chaîne vidéo seule, `perf record -a -g -e task-clock`, tous les fils du système, celui d'interruption du MFC compris : environ 6,8 s de processeur pour 30 s, dont **5,6 s (82 %) pour les caches**) :

| Opération | Fil | Processeur pour 30 s |
|---|---|---|
| nettoyage de chaque image du décodeur (4K P010, 24,9 Mo) quand ffmpeg la rend (`mfc_dec_qbuf` → `vb2_dma_sg_prepare`) | filtres | 1,67 s |
| invalidation de cette image en fin de décodage (`vb2_buffer_done` → `vb2_dma_sg_finish`) | interruption du MFC | 1,65 s |
| attente du verrou du MFC pendant ces nettoyages (`mutex_spin_on_owner`) | décodeur, encodeur | 0,71 s |
| projection et rendu de la cible du G2D à chaque image (tas `system` : nettoyage, puis invalidation) | filtres | 0,81 s |
| nettoyage du tampon de flux du décodeur : **6,2 Mo** pour des paquets de 17 ko | décodeur | 0,43 s |
| nettoyage de l'image importée par l'encodeur (`mfc_enc_buf_prepare` → `end_cpu_access`) | encodeur | 0,33 s |

Le processeur n'écrit ni ne lit jamais les images du décodeur : le G2D les lit directement. Ces nettoyages ne servent à rien dans cette chaîne, mais le noyau ne peut pas le savoir.

**Les corrections** :
- **(A) indications de cache de V4L2**. `exynos_mfc` (Pixel Server, `noyau/gs101/modules/video/mfc/mfc.c`) accepte maintenant `V4L2_BUF_FLAG_NO_CACHE_CLEAN` et `NO_CACHE_INVALIDATE` sur ses files CAPTURE (`allow_cache_hints`). Le correctif `0101` ajoute aux décodeurs v4l2m2m l'option `capture_cpu` (1 par défaut). À 0, seul un périphérique lit les images, et ffmpeg pose les deux indications à partir du deuxième QBUF de chaque tampon : le premier nettoie les pages neuves, mises à zéro par le noyau. Les encodeurs posent toujours `NO_CACHE_CLEAN` sur leur flux, que le processeur lit (recopie) sans jamais l'écrire ; l'invalidation reste. Si `scale_g2d` doit malgré tout lire une image au processeur (repli swscale), il invalide d'abord les caches par `DMA_BUF_IOCTL_SYNC` (`0014`). Un pilote qui n'annonce pas `V4L2_BUF_CAP_SUPPORTS_MMAP_CACHE_HINTS` (le `exynos_mfc` installé aujourd'hui) ignore les indications.
- **(B) le flux du décodeur nettoyé sur ses seuls octets**. `exynos_mfc` (`mfc_mem.c`, `mfc_dec_vb2.c`) nettoie lui-même les `bytesused` octets écrits par ffmpeg et fait sauter le nettoyage complet de vb2. Le MFC ne lit que ces octets. Aucun changement dans ffmpeg.
- Le serveur passe `-capture_cpu 0` aux décodeurs `hevc_v4l2m2m` et `h264_v4l2m2m` quand `scale_g2d` est le premier filtre, aux mêmes conditions que `-bigocean_cpu 0` (ni tons au processeur, ni désentrelacement ; les sous-titres incrustés le sont après `scale_g2d`, sur ses propres images). Il le fait si son FFmpeg connaît l'option (essai au démarrage, `Hardware.MFCDeviceOnly`).

**Mêmes images au bit près** :
- sortie du G2D en `framemd5` (Interstellar 30 s, 724 images) : 7192b69f2608672f avec le FFmpeg de référence, avec `capture_cpu=1` et avec `capture_cpu=0`, sous chacun des modules ;
- flux H.264 de l'encodeur MFC : 40ea13f5e2d3239d dans les trois cas ;
- décodage MFC lu au processeur, comparé au décodeur logiciel, sous le module (B) : Interstellar 10 s e811dad28b123a6d, Parfaits (H.264) 10 s 70c743ad48f9cb6f, identiques ;
- repli swscale de `scale_g2d` (Heart 4K SDR vers 640×268, 24 images par swscale) : 98f053b59ad54bd3 avec `capture_cpu=1` comme avec 0.

**Mesures**, 3 passes alternées, chacune sous 45 °C. « Processeur » : celui de ffmpeg (`perf stat`). « Système » : tout le système pendant la passe (`/proc/stat`), qui compte aussi le fil d'interruption du MFC, là où se faisait l'invalidation. Durée / processeur / système, médianes :

| Chaîne vidéo seule, Interstellar | durée | processeur | système |
|---|---|---|---|
| module (A), FFmpeg de référence | 7,63 s | 5,11 s | 8,14 s |
| module (A), `0101`, `capture_cpu=1` | 7,64 s | 5,03 s | 8,09 s |
| module (A), `0101`, `capture_cpu=0` | **7,27 s** | **2,66 s** | **4,13 s** |

| Chaîne vidéo seule, `capture_cpu=0`, modules alternés | durée | processeur | système |
|---|---|---|---|
| module (A) | 7,36 s | 2,69 s | 4,53 s |
| module (A) + (B) | 7,35 s | **2,29 s** | **3,76 s** |

| Chaîne complète du serveur (avec le DTS-HD MA vers l'AAC 5.1), Interstellar | durée | processeur | système |
|---|---|---|---|
| module installé, FFmpeg de référence (1.2.0 + `0081`) | 7,67 s | 12,94 s | 16,48 s |
| module (A) + (B), `0101`, `capture_cpu=0` | **7,31 s** | **9,96 s** | **11,68 s** |

Chaîne complète : **−23 % de processeur pour ffmpeg, −29 % pour le système**, −4,7 % de durée. Les passes, dans l'ordre : référence 7,61 / 5,11 / 8,14 ; 7,63 / 5,09 / 8,25 ; 7,72 / 5,20 / 8,11 · `capture_cpu=1` 7,64 / 5,03 / 8,09 ; 7,62 / 4,93 / 7,92 ; 7,70 / 5,07 / 8,33 · `capture_cpu=0` 7,27 / 2,66 / 4,13 ; 7,26 / 2,62 / 4,86 ; 7,39 / 2,76 / 4,07 · (A) 7,32 / 2,60 / 4,54 ; 7,42 / 2,72 / 4,53 ; 7,36 / 2,69 / 3,97 · (A)+(B) 7,32 / 2,36 / 3,80 ; 7,38 / 2,29 / 3,76 ; 7,35 / 2,28 / 3,54.

Deux autres films, chaîne vidéo seule, sous le module (A) + (B) (un seul rechargement, voir l'incident plus bas ; (B) joue donc dans les deux lignes) :

| Film | FFmpeg de référence | `capture_cpu=0` |
|---|---|---|
| Forrest 4K HDR10 (P010) | 6,07 / 3,92 / 6,62 s | **5,96 / 2,12 / 3,25 s** (−46 % / −51 %) |
| Heart 4K SDR (NV12, images de 12 Mo) | 6,81 / 3,21 / 5,01 s | **6,74 / 2,45 / 3,64 s** (−23 % / −27 %) |

**Écartés, avec leurs chiffres** :
- **(C) la cible du G2D**, 0,81 s pour 30 s. Le tas `system` nettoie à chaque projection et invalide à chaque rendu, et le pilote du G2D projette à chaque travail. Pour l'éviter, il faudrait que le G2D garde ses projections d'un travail à l'autre. Mais le tas synchronise alors toutes les projections ouvertes à chaque `end_cpu_access` de l'encodeur : le nettoyage de l'encodeur doublerait (+0,33 s), pour un gain net d'environ 0,5 s. Cela demanderait aussi une option de plus dans `scale_g2d` et dans le serveur (sinon, le processeur lirait des lignes périmées derrière une incrustation de sous-titres). **Gardé pour plus tard** (décision du propriétaire, 2026-12-11). *Repris autrement le 2026-12-12 : voir `0110`, plus bas.*
- **(D) la synchronisation de l'image importée par l'encodeur**, 0,33 s. Elle est nécessaire : quand des sous-titres sont incrustés, `overlay` écrit au processeur dans l'image du G2D avant l'encodeur, et c'est ce nettoyage qui la rend juste.

**Ce qu'il reste à faire, côté Pixel Server** : publier (A) et (B) dans `pixel-server-modules` ; c'est au propriétaire de décider. Avec l'`exynos_mfc` installé, `0101` ne change rien. Le Jellyfin du Pixel gagnerait la même chose s'il pose les mêmes indications.

**Incident pendant les mesures** : le Pixel 6 Pro a redémarré une fois (13 h 22, environ 30 s). Au 17e rechargement d'`exynos_mfc` de la journée, `v4l_id` (udev) a ouvert le nouveau nœud avant la fin de l'installation du cœur, et `mfc_iommu_map_firmware` a déréférencé un domaine IOMMU nul (oops, puis `panic_on_oops`). J'avais chargé le module avec `amorcage=1` d'emblée, alors que le pilote met ce paramètre à 0 précisément pour éviter cette course. Le défaut existait avant ces changements. Au démarrage du téléphone, le pilote est chargé avec `amorcage=1` (`modprobe.conf` de `pixel-server-materiel-gs101`) : la même course y est possible en principe, mais elle n'y a jamais été vue. Les services du téléphone sont repartis d'eux-mêmes. Pour recharger le module sans risque : `insmod` (amorçage à 0), `udevadm settle`, puis `echo 1 > /sys/module/exynos_mfc/parameters/amorcage`.

#### Suite : flux de l'encodeur invalidé sur ses octets, et `0104` (2026-12-11, soir)

**`0104` est retiré le 2026-12-12, avant la 1.3.0.** Contrôle au bit près de la construction arm64 (Pixel 6 Pro, nouveau pilote `exynos_mfc`, chaîne MFC → G2D → encodeur MFC, réglages par défaut) : la sortie ne se répétait plus. Heart en H.264, 8 essais alternés par construction : 1.2.0 stable (8 sur 8), `0101` sans `0104` stable et identique à la 1.2.0 (8 sur 8), `0101` + `0104` différent 4 fois sur 8. Forrest en HEVC, 4 essais : 1 sortie en 1.2.0, 4 avec les deux. La cause est dans le pilote `exynos_mfc`, pas dans `0104` (plus bas, « La cause du défaut de `0104` »). Les gains de `0104` notés ci-dessous ne sont donc pas dans la 1.3.0.

- **Flux de l'encodeur** (`exynos_mfc`, `mfc_mem_inval_stream`). vb2 invalidait tout le tampon de flux de l'encodeur (1,5 Mo en 1080p) à la fin de chaque image, pour des paquets de quelques dizaines de ko. Le pilote n'invalide plus, au DQBUF, que les octets rendus (`data_offset + bytesused`). Au profil (`perf -a`, Interstellar, chaîne vidéo), l'invalidation du fil d'interruption du MFC tombe de 0,23 % à 0,03 % des cœurs, et celle du DQBUF ne se voit pas : environ 0,12 s pour 30 s. C'est trop peu pour ressortir du bruit des passes. Mêmes flux au bit près : H.264 40ea13f5e2d3239d et HEVC 163d9545a3fc7826, identiques sous le module installé et sous le module modifié.
- **`0104` : l'encodeur reprojetait l'image du G2D à chaque image.** Ce profil montrait aussi le nettoyage de l'encodeur passer de 0,41 à 0,66 % d'une passe à l'autre : `vb2_dma_sg_map_dmabuf`. Une sonde (`kprobe`) le compte **720 fois pour 720 images**, alors que le G2D n'alloue que 5 dma-buf. L'encodeur rend chaque tampon avant l'image suivante, et `0012` prenait le premier tampon libre quand aucun n'avait encore ce dma-buf : toujours le même tampon, qui changeait de dma-buf à chaque image. vb2 détachait alors la projection et en refaisait une, avec le nettoyage des caches de toute l'image. `0104` prend le tampon le moins récemment servi : **5 projections** pour 30 s, même flux H.264 (40ea13f5e2d3239d).

  | Interstellar, 3 passes alternées, module (A)+(B)+flux de l'encodeur | durée | processeur de ffmpeg | système |
  |---|---|---|---|
  | chaîne vidéo, `0101` seul | 7,41 s | 2,40 s | 3,70 s |
  | chaîne vidéo, `0101` + `0104` | 7,52 s | **2,20 s** | 4,44 s |
  | chaîne complète, `0101` seul | 7,57 s | 10,48 s | 12,14 s |
  | chaîne complète, `0101` + `0104` | 7,55 s | **9,98 s** | 12,03 s |

  Le processeur de ffmpeg baisse dans chacune des six paires de passes (2,47 → 2,12 ; 2,32 → 2,20 ; 2,40 → 2,26 ; 10,51 → 9,98 ; 10,43 → 10,14 ; 10,48 → 9,96 s). Pour le système, l'écart reste dans le bruit des services du téléphone, qui varie de ±0,6 s d'une passe à l'autre. Sous le module installé aujourd'hui, `0104` ne gagne presque rien sur la chaîne complète (12,97 → 12,87 s, dans le bruit).

#### L'échappement de l'AAC sur ARM : deux essais, aucun gain (2026-12-11, nuit)

Profil de l'encodeur AAC seul sur le Pixel 6 Pro (Interstellar 5.1, 640 kb/s, un fil, `perf` à 1 999 Hz) : `quantize_and_encode_band_cost_ESC` 20,8 %, `nmr_trellis_fwd_vec4` 19,7 %, les paires non signées 5,1 %, les livres 1 à 6 (`cost_small_c`) 4,8 %. Tous les appels chauds (courbes `nmr`, treillis des livres) passent par le coût seul, déjà en NEON (`cost_pairs_neon`, 0031). Dans la fonction, les échantillons attendent pour un tiers les deux racines carrées de l'échappement (puis la lecture de `esc_pow43`), et pour un tiers la somme du coût, paire par paire.

- **En deux passes** : d'abord le terme de chaque paire, sans rien porter d'un tour à l'autre, puis la somme dans le même ordre, avec le même arrêt à `uplim`.
- **Sans racines carrées** : la magnitude `c` ne fait que croître avec `a = |x|·Q`. Une table de 8 192 seuils (le plus petit `a` qui donne chaque `c`) la retrouve donc exactement à partir de l'estimation `scaled × Q34`. La table a été vérifiée sur les 2,1 milliards de flottants positifs, pour les deux arrondis : aucune différence.

Les deux essais donnent les mêmes sorties au bit près (Interstellar 5.1 à 640 et 192 kb/s, Heart 5.1 et stéréo, avec et sans fils, codeurs `nmr`, `twoloop` et `fast`). Ni l'un ni l'autre ne gagne :

| AAC 5.1 640 kb/s, Interstellar lu 4 fois, un fil, 3 passes alternées | durée | processeur |
|---|---|---|
| référence (1er lot) | 5,83 s | 7,81 s |
| deux passes (1er lot) | 5,78 s | 7,67 s |
| référence (2e lot) | 5,82 s | 7,66 s |
| deux passes (2e lot) | 5,77 s | 7,68 s |
| seuils (2e lot) | 6,06 s | 8,01 s |

Le −1,8 % du premier lot ne se retrouve pas au second : c'était du bruit. Avec les fils (14,98 → 14,53 s, puis 14,70 → 14,91 s) et sur la chaîne complète (12,93 → 12,90 s, puis 12,87 → 12,89 s), les écarts restent dans le bruit. Les seuils coûtent 4 % : les quatre lectures de table par voie pèsent plus que les deux `fsqrt` qu'elles remplacent. Rien n'est gardé. Ce qui reste dans l'échappement est la somme dans l'ordre (le prix du bit près) et la dépendance entre les étapes ; la passe avant du treillis (`nmr_trellis_fwd_vec4`, 19,7 %) est la piste suivante.

#### `0106` : la passe avant du treillis `nmr` sur huit candidats en NEON (2026-12-11, nuit)

**Remplacé le 2026-12-12** par la passe par prédécesseur (plus bas). Sur de vrais treillis, cette version ne gagnait en 5.1 que 8 à 9 % sur le X1 au pas de 1, et elle était plus lente que les quatre voies sur l'A76. Les chiffres de la passe seule, ci-dessous, viennent de treillis inventés trop grands.

`nmr_trellis_fwd_vec4` (19,7 % de l'encodeur AAC sur le Pixel) cherche, pour chaque candidat d'une bande, le moins cher de la bande précédente. Pour un vecteur de quatre candidats, sa boucle des `k` forme une chaîne (`bestc` par `fminnm`, puis `bestk`) qu'un seul vecteur ne remplissait pas. `0106` traite huit candidats à la fois sur aarch64 : deux vecteurs de quatre, soit deux chaînes indépendantes dans la même boucle, comme l'AVX2 en un registre. Chaque moitié fait les opérations de la version à quatre voies, écrites de la même façon. Les `k` en plus ne lisent que la bordure `+inf`, qui ne gagne jamais. Les vecteurs de 32 octets de GCC l'auraient fait en une macro, mais GCC ramène leurs comparaisons au scalaire, avec des allers-retours par la pile.

- **Au bit près** : 300 000 treillis aléatoires, dont la moitié pleins d'égalités, donnent les mêmes `bp` et le même dernier candidat ; les sorties AAC sont identiques (Interstellar 5.1 à 640 et 192 kb/s, Heart 5.1 et stéréo, avec et sans fils).
- **La passe seule**, sur des treillis inventés (48 bandes, 40 à 96 candidats, un cœur fixé par `taskset`). Les vrais treillis sont plus petits : le gain de la fonction y est à remesurer, seul celui de l'encodeur entier, plus bas, vient d'un film :

  | cœur | 4 voies | 8 voies |
  |---|---|---|
  | X1 | 73,2 µs | **51,1 µs** (−30 %) |
  | A76 | 89,2 µs | **75,4 µs** (−15 %) |
  | A55 | 558 µs | **405 µs** (−28 %) |

- **L'encodeur entier** (Interstellar 5.1 lu 4 fois, 640 kb/s, un fil, **5 passes alternées**) : 5,82 → **5,71 s** de durée, plus courte dans les cinq paires, et 7,76 → 7,57 s de processeur, plus bas dans quatre paires sur cinq. Avec les fils (14,99 → 14,82 s) et sur la chaîne complète (12,89 → 12,91 s), les écarts restent dans le bruit.

#### `0107` : les livres 1 à 6 de l'AAC en NEON, au bit près (SON-2, 2026-12-11, nuit)

`cost_small_c` (`0034`) calcule le coût seul des livres 1 à 6 pour les courbes `nmr` : 4,6 % de l'encodeur 5.1 à 640 kb/s sur le Pixel, et davantage aux débits courants, où ces livres servent plus. `0107` traite quatre groupes à la fois, un par voie : `vld4q` (ou `vld2q` pour les livres 5 et 6) sépare les coefficients de chaque groupe. Les valeurs des niveaux se lisent avec `vqtbl3q`, dans une copie de la table complétée à 12 flottants, et les bits de chaque code voie par voie. Chaque voie fait les opérations du C dans le même ordre : `t − val·IQ`, `d0² + d1² + d2² + d3²`, puis `rd·λ + bits`. GCC n'en fusionne aucune en `-std=c17`, et les intrinsèques non plus. Seule la somme du coût, avec son arrêt à `uplim`, va groupe par groupe. Les groupes qui restent en fin de bande passent par la boucle du C.

- **Au bit près** : 3 millions de bandes aléatoires (chaque livre, chaque taille de 4 à 96, `uplim` fini ou infini, valeurs `±0`, minuscules et énormes) donnent le même coût et les mêmes bits. Les sorties AAC sont identiques : Interstellar 5.1 à 640 et 192 kb/s, Heart 5.1 à 384, stéréo à 128 et 96 kb/s, avec et sans fils, codeurs `nmr`, `twoloop` et `fast`.
- **La fonction seule** (bandes de 8 à 32 coefficients, les six livres, un cœur fixé) : X1 292 → **173 ms** (−41 %), A76 459 → **241 ms** (−48 %), A55 2,75 → **0,99 s** (−64 %).
- **L'encodeur entier, un fil, 5 passes alternées** :

  | | durée | processeur |
  |---|---|---|
  | Heart stéréo 128 kb/s, lu 4 fois, avant | 2,16 s | 3,06 s |
  | même chose, `0107` | 2,13 s | **2,98 s** (−2,6 %, plus bas dans les 5 paires) |
  | Interstellar 5.1 640 kb/s, lu 4 fois, avant | 5,73 s | 7,57 s |
  | même chose, `0107` | 5,69 s (plus courte dans les 5 paires) | 7,63 s (bruit) |

  Sur la chaîne complète, l'écart reste dans le bruit : 10,12 → 10,14 s de processeur, sur 3 passes. C'est sous le nouveau module `exynos_mfc`, installé ce soir sur le Pixel 6 et le Pixel 6 Pro avec l'accord du propriétaire, d'où la référence à 10,1 s au lieu de 12,9 s.

#### Contrôle au bit près de l'arm64 de la 1.3.0, et des deux pilotes (2026-12-12, nuit)

Conditions : Pixel 6 Pro, Debian 13.8, noyau 7.0.6-1-gs101, fréquences plafonnées par `pixel-server-thermique`, nouveau module `exynos_mfc` (Pixel Server 28591d1) sauf mention. Référence : le FFmpeg arm64 du paquet 1.2.0. On compare les empreintes `framemd5` (ou `md5` du flux), le nombre d'octets et le code de sortie.

- **Première construction (ce0561cd62a7fdd8, avec `0104`) : refusée.** 59 cas, 2 écarts, tous deux sur l'encodeur de la puce. Heart 4K SDR vers H.264 1080p, 30 s, 8 essais alternés : 1.2.0 et `0101` seul, 8 fois la même sortie ; `0101` + `0104`, la bonne sortie 4 fois sur 8. Seules les 1 à 3 dernières images diffèrent, à 42-44 dB de PSNR de la référence : une autre quantification pendant la vidange, rien de visible. Forrest en HEVC : les 2 derniers paquets sur 3 088. La cause est trouvée depuis (plus bas) : des images clés en trop, dues au pilote. Le contrôle du 11 au soir ne portait que sur Interstellar, où le défaut ne s'est pas montré.
- **Construction publiée (ac4129501bef8d12, sans `0104`) : conforme.**
  - Chaîne de la puce (MFC, G2D, encodeur MFC) : Heart, Forrest et Interstellar, H.264 et HEVC, 10 s, 8 essais, en trois variantes (1.2.0, 1.3.0, 1.3.0 avec `-capture_cpu 0`) : 144 essais, 0 écart.
  - 48 autres cas, 0 écart, dont 47 utiles (l'encodeur E-AC-3 n'est dans aucune des deux versions) : décodage AC-3, E-AC-3, AAC et DTS en 24 bits, encodage AAC (6 débits, avec et sans fils, 3 codeurs), AC-3 et FLAC, décodage HEVC et H.264 logiciel et MFC, AV1 par dav1d, tons logiciels et G2D, x264 et x265. BigOcean n'a pas été essayé.
  - DTS (`0081`) : DTS-HD MA et cœur seul, 5.1 et stéréo, 11 320 trames chacun : identiques.
  - Chargement dans des racines neuves, avec les seules dépendances du paquet : Debian 12.15 (glibc 2.36) et 13.8 (glibc 2.41), toutes les bibliothèques trouvées, mêmes sorties.
- **Ancien et nouveau pilote.** Module du paquet (4ced8ab7) contre le nouveau (da79b419), FFmpeg 1.2.0, 10 s, 3 essais : cinq films 4K (décodage, H.264, HEVC) et Parfaits 1080p (décodage), 48 sorties identiques sur 48.
- **Défaut ancien.** Sur l'extrait de Forrest, le MFC annonce « driver decode error » et rend 239 images sur 240, avec les deux pilotes et avec la 1.2.0. Expliqué et corrigé par `0109`, ci-dessous : il ne manquait pas d'image, il y en avait de fausses au début.

#### `0109` : les images RASL sans références ne vont plus au MFC (2026-12-12)

- **La cause.** L'extrait de Forrest commence par une image clé ouverte (CRA), suivie de cinq images RASL qui renvoient à des images d'avant la coupe. La norme demande de ne pas les rendre, et le décodeur logiciel les saute. Le MFC les décodait sans références : cinq images abîmées, toutes datées 0. FFmpeg en gardait une avec `-t 10`, et le décalage faisait tomber la vraie dernière image. Ensuite, les 238 images étaient exactes.
- **Qui le voyait.** Pas les sauts du serveur quand il convertit la vidéo : `-ss` jette ces images, datées d'avant le point demandé (vérifié à 12 et 25 s). Avec `-noaccurate_seek`, elles sortaient (5 à 7 images fausses sur Forrest, 3 sur Interstellar à 25 s). Restent les fichiers qui commencent ainsi. Une chaîne HEVC prise en route devrait être dans le même cas : pas essayé.
- **Le correctif.** Le décodeur V4L2 lit déjà le type de chaque image pour le HDR10. Il retient maintenant si la dernière image clé ouvre la suite (début du flux, fin de séquence, BLA, IDR) et jette les RASL qui la suivent. Le pilote du noyau ne change pas.

**Essais**, Pixel 6 Pro, nouveau module MFC, images P010 4K comparées au décodage logiciel par `framemd5`, horodatages compris :
- Début de cinq films 4K, 10 s : 240 images sur 240 identiques partout, et plus d'erreur du pilote sur Forrest.
- Sauts à 12, 25 et 41 s dans Forrest, Interstellar et Odyssée DV8, avec et sans `-noaccurate_seek`, 3 s : 18 cas, tous identiques.
- Fin de séquence (EOS) au milieu d'un flux recollé : les cinq images fausses disparaissent aussi après la reprise. Le MFC rend deux images valides de plus que le logiciel, qui les abandonne à la coupure. Une erreur du pilote reste annoncée sur ce flux artificiel, comme avant.
- Parfaits en H.264, 20 s : 500 images, comme la 1.3.0.
- MFC, G2D et encodeur MFC, H.264 et HEVC, avec et sans `-capture_cpu 0`, 2 essais : Heart et Interstellar égaux à la 1.2.0. Forrest change, puisqu'il retrouve sa vraie première image ; sa sortie se répète 6 fois sur 6.
- La série entière (66 correctifs) s'applique sur des sources neuves. Pas encore de construction complète du paquet.

#### Contrôle ARM de la série de `main` à 019b6aca, 67 correctifs (2026-12-12, 10:33-10:40)

Le treillis x86 a été réécrit (019b6aca), et `0106` touche le même fichier. Les 67 correctifs s'appliquent avec `--fuzz=0` et `ffmpeg` se compile pour aarch64 (arbre de travail mis au niveau de la série, pas le paquet complet). Pixel 6 Pro, contre la 1.3.0 publiée :
- **48 cas AAC sur 48 identiques** : deux bruits à 96, 192 et 320 kb/s, trois films en stéréo (128, 192, 256 kb/s) et en 5.1 (256, 384, 448 kb/s), avec un fil et avec les fils par défaut.
- Encodeur AAC 5.1 à 384 kb/s, 30 s d'Interstellar, décodage du FLAC compris, un fil sur un X1 (`taskset -c 6`), médiane de 5 passes alternées : 1.3.0 1,41 s, série avant 019b6aca 1,33 s, série actuelle 1,31 s. ARM n'a rien perdu.
- Chaîne de la puce avec `0110` : mêmes empreintes que plus bas, 9,53 s de processeur avec le son contre 10,86 s avec `output_cpu=1`, 3,85 s contre 6,20 s pour trois films.

Piste non essayée sur ARM, venue de x86 : garder le minimum de chaque candidat, et relire le chemin en cherchant la première somme égale à ce minimum, sans porter l'indice.

#### `0110` : la sortie du G2D dans un tas sans cache, deux fois moins de processeur (2026-12-12, 09:50-10:20)

- **L'idée.** Garder les projections du G2D ne rapportait que 0,5 s. Android règle la question autrement : un tas dma-buf `system-uncached`, nettoyé une fois à l'allocation, que le processeur voit sans cache. Plus rien à nettoyer ni à invalider, ni pour le G2D, ni pour l'encodeur : les points (C) et (D) et la reprojection que visait `0104` tombent ensemble.
- **Ce qu'il faut.** Le module `tas-sans-cache` (dépôt Pixel Server, `noyau/gs101/modules/video/tas-sans-cache`), à part des pilotes du G2D et du MFC. Dans FFmpeg, `0110` ajoute à `scale_g2d` l'option `output_cpu` (1 par défaut : rien ne change). À 0, la sortie vient de ce tas, ou du tas `system` s'il manque.
- **Le serveur** passe `output_cpu=0` quand son FFmpeg connaît l'option (essai au démarrage, `Hardware.G2DDeviceOnly`), sauf quand des sous-titres sont incrustés : le processeur lit alors l'image, et ce serait lent (1,1 Go/s contre 7,9).
- **Accès.** Sous `DevicePolicy=closed`, il faut `DeviceAllow=/dev/dma_heap/system-uncached rw` et le groupe `video` sur le nœud. Sans accès, FFmpeg reprend le tas `system`.

Pixel 6 Pro, module 6a925a47 chargé par `insmod`, pilote MFC f350966, même binaire (série de `main` + `0110`), `capture_cpu=0`, 30 s de film 4K vers 1080p H.264 à 6 Mb/s, 5 passes alternées, départ visé sous 48 °C. Médianes, durée / processeur de FFmpeg / processeur du système :

| Chaîne vidéo | `output_cpu=1` | `output_cpu=0` | FFmpeg |
|---|---|---|---|
| Interstellar HDR10 | 7,46 / 2,33 / 3,69 s | 7,43 / **1,06** / 2,26 s | −55 % |
| Forrest HDR10 | 6,29 / 2,38 / 3,39 s | 6,13 / **1,10** / 2,27 s | −54 % |
| Heart SDR | 6,96 / 2,67 / 4,18 s | 6,85 / **1,38** / 2,63 s | −48 % |

| Autres charges, 3 passes alternées | `output_cpu=1` | `output_cpu=0` |
|---|---|---|
| Interstellar 30 s avec le son (DTS-HD MA vers AAC 5.1) | 7,67 / 11,01 / 12,91 s | 7,46 / **9,54** / 11,38 s (−13 %) |
| les trois films à la fois, 20 s chacun | 13,57 / 6,33 / 9,88 s | 13,46 / **3,74** / 7,58 s (−41 %) |

La durée bouge à peine : c'est la puce qui la fixe. Une passe « trois films » a compté 14,59 s pour le système au lieu de 7,3 à 7,6 ; FFmpeg n'y était pas plus lourd, une autre session était ouverte sur le téléphone.

**Mêmes octets** avec 0 et avec 1 : les trois films en H.264 et en HEVC (720 paquets, 3 essais chacun à 0), la chaîne avec le son, les trois à la fois. Et aussi quand le processeur touche l'image : lecture brute, x264, incrustation par `overlay`, repli swscale. Se tromper de réglage coûterait donc du temps, pas une image. Le tas seul : 1 500 tampons, 0 erreur, mémoire rendue.

**Installé le 2026-12-12 vers 10:22 sur le Pixel 6 et le Pixel 6 Pro**, avec l'accord du propriétaire : `/root/pose-tas.sh` (module 8bae40ca, règle udev `67-protoflix-tas-sans-cache.rules`). Sur le Pixel 6, `DeviceAllow` est ajouté aux services `protoflix` et `protoflix-media` (`tas-sans-cache.conf`), sans redémarrage. Essai sous le compte `protoflix-media`, avec la même liste de périphériques et les principales restrictions de ce service : le tas s'ouvre, et Heart 6 s donne les mêmes empreintes avec `output_cpu` 1 et 0, celles du Pixel 6 Pro.

**Redémarrage éprouvé sur le Pixel 6 Pro** (2026-12-12, 10:24, revenu en 43 s) : le module se charge seul avec le G2D, `/dev/dma_heap/system-uncached` est au groupe `video`, et le pilote MFC 527c46a9 est bien celui qui est chargé. Mêmes empreintes qu'avant sur tous les cas refaits. Médianes de 3 passes, processeur de FFmpeg, `output_cpu` 1 puis 0 : 10,72 et 9,52 s avec le son (−11 %), 6,25 et 3,61 s pour trois films à la fois (−42 %). Le Pixel 6 n'a pas été redémarré.

**Pas encore fait** : le gain attend une version de ProtoFlix avec `0110` (la 1.3.0 ne connaît pas l'option) ; pas de paquet arm64 complet avec `0110` ; module pas publié.

#### La cause du défaut de `0104` : le pilote MFC rejoue les réglages du départ (2026-12-12, 09:13-09:45)

- **Ce qui se passe.** L'encodeur du MFC travaille par une file (NAL-Q). Quand elle s'arrête, par exemple à la vidange, le pilote reprend les images pas encore encodées et les renvoie. Il repose alors les réglages de chaque tampon marqué « déjà appliqué » (`updated`). Or cette marque n'était jamais effacée. Le tampon de la première image porte les réglages du départ : GOP, débit, bornes de qualité. S'il revient dans la file à ce moment, la puce les reçoit une seconde fois, relance une séquence et fait une image clé de trop.
- **La preuve.** Le relevé des entrées de la file (`nal_q_dump`) montre, dans un mauvais essai, l'image renvoyée avec `ParamChange` à 0x15, 12 images de GOP et 5 428 870 b/s, et un paquet de 68 593 octets au lieu de 22 356. File coupée (`nal_q_disable`), `0104` est stable 25 fois sur 25.
- **Pourquoi `0104`.** Il fait tourner les tampons, et plusieurs images attendent alors ensemble. Sans lui, FFmpeg n'a en pratique qu'une image en attente. **La 1.3.0 n'est pas touchée** : 5 encodages de 20 s de Heart restent identiques pendant qu'un second démarre et s'arrête en boucle.
- **La correction** est dans le pilote (dépôt Pixel Server, `mfc_enc_ctrl.c`) : la marque ne vaut plus que pour l'envoi en cours. Module 527c46a9, chargé en mémoire sur le Pixel 6 Pro pour les essais, puis remplacé par le module d'avant. **Installé le 2026-12-12 vers 09:45 sur le Pixel 6 et le Pixel 6 Pro**, avec l'accord du propriétaire (`/root/pose-mfc.sh`, fichier `exynos_mfc-f350966.ko`) ; pas publié dans le paquet des modules. Contrôles après la pose : 18 essais de la puce sur 18 identiques au Pixel 6 Pro ; sur le Pixel 6, Heart 6 s en H.264 et en HEVC avec le FFmpeg 1.3.0 du paquet, mêmes empreintes avant, après et sur le Pixel 6 Pro.

| Heart, 5 s, H.264, `0101` + `0104` | Sorties fausses |
|---|---|
| module installé (da79b419) | 6 sur 25 |
| module corrigé (527c46a9) | **0 sur 60** |

Avec le module corrigé : `0104` égal à la 1.2.0 sur Heart, Forrest et Interstellar, en H.264 et en HEVC, 12 essais chacun (72 sur 72), et sur 4 encodages de 20 s à côté d'un second. Les 48 sorties du contrôle des pilotes (FFmpeg 1.2.0) sont celles du module installé.

**`0104` ne revient pas** : il lui faut ce pilote sur l'appareil, il ne gagne que 0,2 à 0,5 s de processeur pour 30 s de film, et `0110` supprime ce nettoyage autrement.

#### `0106`, nouvelle version : la passe avant par prédécesseur, en NEON (2026-12-12, 08:56-09:05)

`FWDROW` (`a4f2e429`, écrit pour le x86) parcourt les prédécesseurs au lieu des `k`, ne garde que les coûts et recherche le chemin à la fin. Instanciée telle quelle en quatre voies, elle gagne déjà sur les trois types de cœur. Deux changements vont plus loin :

- **Seuls les vecteurs qui portent un candidat sont calculés**, de un à quatre. Les vrais treillis ont 11 à 17 candidats par bande, et la boucle en calculait toujours seize, ou trente-deux dès le dix-septième.
- **Le chemin est relu par quatre prédécesseurs à la fois.** Chaque voie garde son premier moins cher, puis le plus petit indice parmi les voies égales : toujours le premier des égaux.

**De vrais treillis**, capturés dans l'encodeur (un appel sur 997). Pixel 6 Pro, charge 0,3 à 1,2, un cœur fixé, médiane de 7 passes, en µs par passe avant :

| Son, pas, cœur | 4 voies | Ancien `0106` | `FWDROW` | **Retenu** |
|---|---|---|---|---|
| Heart 5.1, pas 1, X1 | 5,31 | 4,86 | 4,45 | **3,05** |
| Heart 5.1, pas 1, A76 | 6,75 | 7,01 | 6,06 | **4,12** |
| Heart 5.1, pas 1, A55 | 40,79 | 36,71 | 27,73 | **22,67** |
| Heart 5.1, pas 8, X1 | 2,77 | 2,81 | **2,16** | 2,32 |
| Heart 5.1, pas 8, A76 | 3,78 | 4,26 | 3,34 | **2,97** |
| Heart 5.1, pas 8, A55 | 20,07 | 19,61 | 14,93 | **13,52** |

Au pas de 1, la version retenue prend 37 à 42 % de moins que l'ancien `0106` sur les trois sons, Interstellar 5.1 et Heart stéréo compris. Au pas de 8, sur le X1, `FWDROW` telle quelle reste 5 à 10 % plus rapide ; le pas de 1 pèse plus, la version retenue gagne au total.

**L'encodeur entier**, un seul binaire qui choisit la version, 7 passes alternées après une passe chaude, médianes, durée · processeur en secondes :

| Son | Cœur | Ancien `0106` | `FWDROW` | **Retenu** |
|---|---|---|---|---|
| Heart 5.1, 640 kb/s | X1, 1 fil | 1,65 · 1,64 | 1,62 · 1,61 | **1,55 · 1,55** |
| Heart 5.1, 640 kb/s | A76, 1 fil | 2,27 · 2,25 | 2,21 · 2,20 | **2,11 · 2,09** |
| Interstellar 5.1, 640 kb/s | X1, 1 fil | 1,55 · 1,54 | 1,51 · 1,51 | **1,43 · 1,42** |
| Interstellar 5.1, 640 kb/s | A76, 1 fil | 2,15 · 2,13 | 2,07 · 2,05 | **1,94 · 1,93** |
| Heart stéréo, 192 kb/s | X1, 1 fil | 0,65 · 0,65 | 0,65 · 0,64 | **0,62 · 0,62** |
| Heart stéréo, 192 kb/s | A76, 1 fil | 0,93 · 0,92 | 0,90 · 0,90 | **0,87 · 0,86** |
| Heart 5.1, 640 kb/s | tous, auto | 1,31 · 3,68 | 1,16 · 3,34 | 1,22 · 3,51 |
| Interstellar 5.1, 640 kb/s | tous, auto | 1,23 · 3,76 | 1,13 · 3,54 | 1,08 · 3,35 |
| Heart stéréo, 192 kb/s | tous, auto | 0,59 · 1,44 | 0,52 · 1,32 | 0,51 · 1,30 |

Sur un cœur fixé : **5 à 9 % de processeur en moins**. En automatique, 5 à 11 %, mais le placement des fils fait varier ces passes : `FWDROW` et la version retenue n'y sont pas départagées. La chaîne vidéo complète n'a pas été remesurée.

**Au bit près :**
- 300 000 treillis aléatoires contre la version à quatre voies (égalités, candidats hors de portée, 1 à 96 candidats, jusqu'à 128 bandes, pas de 1, 2, 3, 4 et 8) : mêmes chemins. 20 000 autres sous `-fsanitize=address,undefined` : rien.
- L'encodeur contre l'arm64 publié de la 1.3.0, avec les mêmes 142 cas que pour `0108` : 0 écart, 123 730 trames.
- La série entière s'applique sans décalage (`--fuzz=0`) sur des sources neuves. Pas encore de construction complète du paquet.

Bancs : `bench/aac-treillis-reels.c` et `bench/aac-treillis-alea.c`, qui incluent `aacenc_trellis_protoflix.c` et se compilent depuis l'arbre de FFmpeg.

## Un saut sans rouvrir la carte : ce que coûte le démarrage de FFmpeg (2026-12-11)

**La question** (plan V2, « FFmpeg qui dure d'un saut à l'autre ») : à chaque saut, le serveur tue FFmpeg et en lance un autre. Quelle part du saut tient au démarrage, et donc qu'économiserait un FFmpeg gardé ?

**Mesure.** Portable au calme : RTX 3050 (pilote 620.73, mode persistance désactivé, `DynamicPowerManagement=2`), iGPU Vega (`renderD128`), FFmpeg du paquet (07f70790). Fichiers chauds (lus avant), carte réveillée. 3 passes après une passe chaude, à 3 endroits du film (`bench` : `relance.sh`, `relance2.sh`, `relance3.sh`, scripts du banc non gardés). Durée de chaque commande, de son lancement à sa fin, en ms :

| Étape | Forrest 4K HDR10 | Heart 4K SDR |
|---|---|---|
| FFmpeg lancé, rien fait (`-version`, ou 1 image lavfi) | 9-11 | 9-11 |
| Ouvrir le fichier, sauter, lire un paquet | 13-14 | 11-12 |
| **Ouvrir CUDA** (`-init_hw_device cuda`, une image envoyée) | **248-252** | **243-278** |
| Ouvrir CUDA et NVENC (une image 1080p encodée) | 296-318 | 292-366 |
| NVDEC jusqu'à la première image après le saut (CUDA compris) | 415-568 | 387-476 |
| Chaîne RTX du serveur, première image encodée | 570-598 | 443-502 |
| Chaîne RTX du serveur, 1 s de film | 630-638 | 510-591 |
| Ouvrir x264 (une image) | 28-29 | 28 |
| Décodage processeur jusqu'à la première image | 793-974 | 373-519 |
| Chaîne processeur (zscale, nos tons, x264), 1 s de film | 1 250-1 366 | 744-1 008 |

Autres cartes, mêmes conditions (3 passes) : ouvrir VA-API 39 ms (avec l'encodeur H.264 : 47-51) ; Vulkan sur la Vega 148-152 ms ; Vulkan sur la RTX 668-697 ms. Un contexte CUDA ouvert et au repos prend 46 Mio sur la carte.

**Ce que ça dit :**
- **Sur Nvidia, ouvrir CUDA fait 40 à 50 % d'un saut** (≈ 250 ms sur 510-640), et NVENC ≈ 50 ms de plus. Lancer le processus (10 ms) et ouvrir le fichier (12 ms) ne comptent pas.
- **Sur la Vega avec nos tons Vulkan,** ≈ 190 ms (Vulkan et VA-API). **Sur le processeur seul,** ≈ 40 ms : le saut y est fait du décodage jusqu'à la cible, qu'aucun processus gardé n'évite.
- **Un FFmpeg de réserve, carte déjà ouverte, prend donc l'essentiel du gain**, sans toucher au cœur de FFmpeg : le serveur lui envoie sa commande au moment du saut. Le FFmpeg qui dure tout le film (re-saut dans le même processus, sortie HLS relancée dans un autre dossier) gagnerait en plus NVDEC, NVENC et la fin de l'ancien processus (≈ 100-150 ms), pour une refonte des outils de FFmpeg (ordonnanceur, vidage des files) : à reconsidérer après la réserve.
- **À surveiller :** une réserve garde la carte éveillée. Sur un portable dont la RTX s'endort (`DynamicPowerManagement=2`), elle ne doit vivre qu'autour d'une lecture, comme le réveil de la carte à l'ouverture de la page d'un titre.

### Le FFmpeg de réserve, prototype (branche `claude/ffmpeg-reserve`, 2026-12-11)

**Le principe.** Le correctif `0102` ajoute `-pf_reserve` à `ffmpeg` : il ouvre la carte (`-init_hw_device cuda=cu`), écrit `pf_ready`, puis lit sa vraie commande sur son entrée standard. Sous Linux, l'entrée standard est une paire de sockets Unix, et le film arrive avec la commande (`SCM_RIGHTS`) : la réserve ne pourrait pas l'ouvrir elle-même. Sous Windows, c'est un tube, et le film est lu par son chemin. Le serveur (`reserve.go`) garde une réserve tant qu'une conversion tourne sur la carte Nvidia, puis 90 s. Une conversion la prend à son départ, et la suivante est lancée 3 s plus tard. Sous Linux, le dossier de la réserve devient celui de la conversion par un renommage : le processus et les règles de son confinement suivent le dossier, pas son nom.

**Un piège trouvé en route.** Le cache CUDA de la réserve était donné par un chemin absolu. Après le renommage, ce chemin ne menait plus à rien : les noyaux des filtres étaient recompilés, et chaque saut prenait **600 ms de plus**. Il est maintenant donné relatif au dossier de travail.

**Mesure, par `Engine.Start` comme le gestionnaire l'appelle** (`TestReserveSeeks`, du départ jusqu'au premier segment et à la liste écrits). Portable au calme (charge < 1), RTX 3050, FFmpeg du paquet avec `0102`, chaîne choisie par `playback.Decide` pour un navigateur en 1080p. Quatre extraits longs de 12-13 min, quatre positions chacun ; à chaque position, trois sauts à la suite :
- **à froid :** aucun autre processus sur la carte ;
- **pilote gardé ouvert :** une réserve présente, non utilisée ;
- **réserve :** le saut fait par la réserve.

| Extrait | À froid | Pilote gardé ouvert | Réserve |
|---|---|---|---|
| Forrest 4K HDR10 | 319-346 | 259-315 | **151-207** |
| Heart 4K SDR | 263-305 | 232-270 | **130-165** |
| Interstellar 4K HDR10 | 325-547 | 298-520 | **196-424** |
| L'Odyssée 4K HDR10 IMAX | 497-833 | 470-755 | **361-647** |

En ms. La première position de Forrest est écartée (environ 1 s dans les trois cas : la lecture à froid de cette partie du fichier).
- **La réserve gagne 110 à 175 ms par saut**, soit 35 à 50 % d'un saut court. Le premier segment est **le même au bit près** dans les trois cas, à chaque saut.
- **Garder seulement le pilote ouvert** (comme le ferait le mode persistance de Nvidia) gagne 25 à 35 ms : l'essentiel vient du contexte CUDA déjà fait.
- **FFmpeg seul** (`reserve_bench.py`, 1 s de film vers `null`, Forrest et Heart, 3 passes à 3 positions) : 493-666 ms relancé contre **357-477 ms** sur une réserve.
- **Sous Windows** (tour, GTX 1080, FFmpeg seul, petit extrait H.264 1080p vers 720p) : 299-302 ms contre **205-212 ms**.

**Ce que le prototype ne fait pas encore :**
- la réserve n'est pas utilisée quand le moteur passe par le service des médias (`mediaexec.Service()`, l'installation confinée par compte séparé) : la transmission du descripteur par son lanceur reste à vérifier ;
- ses 46 Mio de carte ne sont pas comptés dans le budget de mémoire ;
- le premier saut d'une séance n'a pas de réserve : elle naît au premier départ sur la carte, et pourrait naître à l'ouverture de la page d'un titre, avec le réveil de la carte ;
- une réserve n'est pas épinglée aux cœurs rapides comme une conversion seule (`claimCPUs`) ;
- Nvidia seulement : sur la Vega (Vulkan et VA-API, ≈ 190 ms à l'ouverture), le même mécanisme vaudrait d'être mesuré.

### La réserve sous confinement, sur la Vega, et prête dès la page d'un titre (2026-12-11, après-midi)

**Confinée.** Sous le lanceur (Landlock, seccomp) puis par le service des médias (`TestReserveSeeks` avec `RESERVE_LAUNCHER`, et `RESERVE_SERVICE=1`), RTX 3050, Forrest et Heart, 3 positions chacun :

| Mode | À froid | Pilote gardé ouvert | Réserve |
|---|---|---|---|
| Confiné par le lanceur | 275-444 | 242-384 | **129-274** |
| Service des médias | 270-457 | 236-382 | **129-274** |

Même premier segment au bit près à chaque saut. Le processus de réserve est bien confiné : `Seccomp: 2`, `NoNewPrivs: 1`, entrée standard sur la socket. Un moteur confiné avait son cache CUDA sous `HOME`, un chemin absolu, perdu au renommage du dossier (600 ms de plus par saut, comme sans confinement). Le bac à sable donne maintenant `CUDA_CACHE_PATH=.nv/ComputeCache`, relatif au dossier du moteur : le même endroit qu'avant.

**Vega du portable (iGPU AMD), FFmpeg seul.** La commande que le serveur donne à chaque chaîne (`TestReserveArgs`), 1 s de film vers `null`, 3 passes à 3 positions, en ms :

| Chaîne | Relancé | Réserve | Gain |
|---|---|---|---|
| Vega, Forrest 4K HDR10 (Vulkan : décodage, nos tons, `h264_vulkan`) | 545-796 | 421-650 | **120-180** |
| Vega, Heart 4K SDR (VA-API seul) | 375-526 | 373-489 | 0-40 |
| RTX, Forrest 4K HDR10 | 432-578 | 303-435 | **95-165** |
| RTX, Heart 4K SDR | 430-518 | 301-365 | **125-160** |

- **Sur la Vega, la réserve vaut pour le HDR** : ouvrir Vulkan coûte environ 150 ms, ouvrir VA-API 40. Le prototype ne fait de réserve que pour Nvidia. L'étendre à la chaîne Vulkan d'AMD et d'Intel (une réserve par jeu de cartes, `drm` puis `vulkan@dr`) est la suite.
- Le premier essai sur la RTX ne montrait aucun gain : la commande du serveur n'ouvre la carte que par `-hwaccel cuda`, et le script lançait sa réserve sans carte. La réserve du serveur ouvre toujours `cuda=cu`, que le décodeur trouve par son type.

**Prête dès la page d'un titre.** `Wake`, à l'ouverture de la page d'un titre, fait naître la réserve de la carte Nvidia (une par carte), au lieu d'ouvrir la carte puis de la refermer. Elle est rendue au bout de 60 s si aucune lecture ne commence, et 60 s après la dernière conversion sur la carte.

**Mémoire de la carte.** Une réserve qui attend tient 46 Mio ; prise, elle devient le contexte de la conversion. Elle ne naît que si le budget de la carte (`MemoryBudget`) a ces 46 Mio en plus des conversions en cours (`Manager.CardRoom`). Une carte pleine n'a pas de réserve, et aucun spectateur ne perd sa place pour elle.

## Workers distants : la conversion pendant la lecture (étape 3d, 2026-12-11)

**Montage.** Coordinateur sur Zetta (i5-2450M, Debian 13), construction de la branche `claude/workers-3d` (version `1.2.0-3d`), avec le FFmpeg 9.1-protoflix du paquet 1.2.0. Worker sur le portable Ubuntu (RTX 3050 Laptop, NVENC), même construction, lancé à la main (`protoflix worker`). Les deux voient le film par leur propre dossier (`PROTOFLIX_SOURCE_MAP`). Réseau : Zetta en filaire, le portable en Wi-Fi, même réseau local. Le portable était chargé par d'autres sessions pendant les mesures (charge moyenne 9 à 13 sur 12 fils, quatre conteneurs Docker), et sa carte à 0 % avant la première lecture.

**Lecteur.** Un lecteur simulé sur Zetta, comme `bench/banc_long_windows.py` : client web H.264 1080p 8 bits, qualité `1080p`, 30 s d'avance, position rapportée toutes les 5 s, une attente comptée quand la seconde suivante n'est pas là. Film : Interstellar 4K HEVC HDR10 + DTS (12 min 06). Sur ce film et ce client, le plan va au worker (`only_chain` : l'iGPU de Zetta ne tient pas une 4K HDR, le worker la convertit avec la RTX). Le chiffre est le temps vu par le lecteur sur Zetta, réponse du coordinateur comprise.

| Mesure | Résultat |
|---|---|
| Premier segment, worker déjà là, carte endormie | 2,34 s (essai de 20 s) |
| Premier segment, carte réveillée | 0,81 s et 2,07 s |
| 10 minutes de lecture | 600 s lues, 316 segments, **0 attente** |
| Saut en avant (+180 s, vers 3 min 30) | réponse 0,78 s, premier segment 0,79 s, 0 attente |
| Saut en arrière (-120 s, vers 2 min 30) | réponse 0,89 s, premier segment 0,90 s, 0 attente |

**Ce que ça dit :** le passage par le coordinateur (le worker envoie chaque segment, le coordinateur le sert) ne se voit pas à la lecture. Un saut coûte moins d'une seconde, comme une conversion locale sur la même carte. La reprise après la chute du worker reste à mesurer sur ce banc ; elle est couverte par les tests (`TestAWorkerGoneGoesOnHere`, `TestASeekWithoutItsWorkerGoesHere`).

## Accès distant des applis : le téléphone en 4G (ADR 0067, 2026-12-11)

**Montage.**
- Serveur : construction de la branche `claude/acces-distant-applis-de28f6`, sur Zetta (i5-2450M, Debian 13), derrière la box Free de la maison, sans port ouvert, IPv6 globale. Zetta faisait tourner en même temps un ffmpeg d'une autre session (charge 6, environ 400 % de CPU), et le serveur d'essai tournait sous `nice -n 10`.
- Rendez-vous : pfmeet d'OVH (`meet.protoflix.club:7845`), non modifié.
- Téléphone : Pixel 9 Pro du propriétaire, en 4G/5G Free (IPv6, IPv4 derrière un CGNAT), USB seulement pour adb.
- Médias : un film d'essai de 3 min, H.264 1080p à 8 Mbit/s constants plus AAC, et trois morceaux FLAC 16 bits / 44,1 kHz.
- Sonde : `server/cmd/awayprobe` lancé sur le téléphone, avec le même client `away` que l'appli. Chaque essai est un nouveau processus et rouvre la voie à froid. Les essais sont espacés de 8 s.

| Mesure (sonde) | Résultat |
|---|---|
| Voie ouverte, à froid | 1,50 à 1,78 s (7 essais), toujours IPv6 |
| Aller-retour d'une requête | 50 à 80 ms |
| Film, lecture directe : session / premier octet / 2 premiers Mo | 78 à 105 ms / 81 ms / 0,82 à 0,92 s |
| Film : du clic aux 2 premiers Mo | 0,87 à 1,02 s |
| Débit soutenu | 38,2 / 37,9 / 47,5 Mbit/s sur 20 Mo ; 28,1 à 42,1 Mbit/s sur 5 Mo |
| Musique FLAC : du clic aux 256 premiers Ko | 0,19 à 0,25 s |
| Réouverture 8 s après, avant le correctif du port | 9,3 et 10,4 s (attente de l'annonce suivante du serveur) |
| Réouverture 8 s après, avec `meet.AppPort` | 1,50 à 1,72 s (4 essais) |

**Dans l'appli** (copie de débogage `dev.protoflix.mobile.away`) :
- voie ouverte en 1,5 à 1,6 s au lancement ;
- le film part en HLS : premier segment servi 1,27 et 1,31 s après la demande de session (côté serveur), image en mouvement environ 1,5 s après le toucher ;
- musique : 250 ms côté serveur entre « Écouter » et l'envoi du fichier.

Volume consommé : environ 160 Mo.

### La TV par le rendez-vous (2026-12-11, nuit)

**Montage.**
- TV de référence HYUNDAI 4K (Android 14, Mali-G31, userland 32 bits), en Wi-Fi, appli de débogage avec `libpfaway.so` armeabi-v7a, compte d'essai.
- Serveur d'essai sur Zetta, comme pour le téléphone. Même réseau que la TV : Zetta refusait le TCP de la TV vers 8397 (nftables, pendant l'essai seulement), pour que l'appli passe par le rendez-vous, ici en IPv6 dans la maison.
- Même film d'essai (H.264 1080p, 8 Mbit/s, index en fin de fichier).

| Mesure | En direct | Par le rendez-vous |
|---|---|---|
| Voie ouverte au lancement de l'appli | — | 1,33 à 1,36 s |
| Sonde sur la TV : voie ouverte | — | 1,38 s (5,4 s à la première après une pause) |
| Aller-retour | — | 4 ms |
| Débit | ~48 Mbit/s (4 Mo de la mesure de débit en 0,69 s) | 9,4 à 44 Mbit/s (20 Mo, 6 essais) |
| Session créée (depuis la mesure de débit) | 0,29 s | 1,54 s |
| Lecture lancée | 5,0 s | 7,3 s |

Le départ lent, autant en direct, vient de l'index en fin de fichier (plusieurs plages avant la première image) et de cette TV.

### Le téléphone en IPv4 seule (2026-12-11, 23:44)

**Montage.** Comme pour le téléphone en 4G plus haut, mais la sonde ne connaît que l'adresse IPv4 du rendez-vous (`meet.protoflix.club:7845`). Le Pixel 9 Pro est en 4G Free (IPv4 derrière le CGNAT de l'opérateur), Wi-Fi coupé par un script détaché pendant 40 s. Côté serveur : Zetta derrière la box Free, en IPv4 (NAT de la box). Essais espacés de 8 s ; 2 Mo pour le débit, pour ménager le forfait.

| Mesure | Résultat |
|---|---|
| Voie ouverte, à froid | 1,74 / 1,93 / 1,84 s, par IPv4 |
| Aller-retour | 54 à 63 ms |
| Film : du clic aux 2 premiers Mo | 0,95 / 1,00 / 1,14 s |
| Débit sur 2 Mo (montée en régime comprise) | 27,1 / 21,4 / 16,3 Mbit/s |
| Musique : du clic aux 256 premiers Ko | 0,31 / 0,25 / 0,18 s |

## Liens entre serveurs : la conversion chez celui qui reçoit (ADR 0050, 2026-12-11)

Quand A, le serveur qui a le film, ne convertit pas pour le lien, ou le ferait en partie sur son processeur, B (qui reçoit) lit l'original chez A et le convertit lui-même. FFmpeg reçoit l'original par un tuyau, sans réseau. Le détail est dans [l'étude](../../docs/design/federation/conversion-chez-celui-qui-recoit.md).

**Conditions de l'essai :**
- **A = Zetta** : i5-2450M, puce Intel HD 3000 en VA-API (décode le H.264, pas le HEVC ; encode le H.264).
- **B = le portable** : Ryzen 5 5600H, RTX 3050, NVENC.
- Deux serveurs d'essai de la branche `claude/conversion-receveur`, avec le FFmpeg 9.1 du projet des deux côtés.
- Réseau local de la maison : Ethernet pour Zetta, Wi-Fi pour le portable.
- Lecteur simulé demandant du H.264 en HLS, au plus 1280×720 ou 1920×1080.
- Temps pris depuis le PC de développement, qui télécharge les segments l'un après l'autre. « Vitesse » : secondes de film reçues par seconde écoulée.
- **Le portable portait la charge d'une autre session** (construction d'un pilote, charge 11 à 24 pour 12 fils). Ses chiffres sont donc plutôt pessimistes.
- Écartés : le premier essai après le démarrage (29,7 s, la carte endormie se réveillait), et ceux qui tombaient pendant le banc de démarrage des serveurs.

| Film (débit de l'original) | Conversion | Qui convertit | Premier segment | Vitesse |
|---|---|---|---|---|
| Tulsa, H.264 1080p (4,2 Mb/s), depuis 2 min | → 720p | A (tout sur la puce Intel) | 0,37–0,39 s | 8,3–8,4× |
| idem, conversion refusée pour le lien | → 720p | B | 1,1–2,5 s | 13–17× |
| Tulsa depuis le début, conversion refusée | → 720p | B | 2,3 s | 11× |
| Sintel, H.264 1080p (10,6 Mb/s), depuis 5 min | → 720p | A | 0,36 s | 9,9× |
| idem, conversion refusée | → 720p | B | 1,8 s | 12,3× |
| Heart, HEVC 3840×1600 (16,9 Mb/s), depuis 1 min | → 1080p | A (le processeur décode) | 2,6 s | 1,11× |
| idem, avec la règle « tout sur la carte » | → 1080p | B | 1,2–1,3 s | 10,6–11,9× |

**À retenir :**
- Quand B convertit, le premier segment arrive 1 à 2 s plus tard : B doit lire l'en-tête de l'original et trouver chez A le bloc juste avant la position.
- A garde donc la conversion quand il fait tout sur sa carte. Sinon, si B a une carte qui fait tout, c'est B qui convertit.

## Aperçus et copies hors ligne par les tons de la lecture (PLAN-V2 A-3, A-4, 2026-12-11, soir)

Branche `claude/apercus-hors-ligne`. Mesures sur Zetta (i5-2450M, 2 cœurs, 4 fils, au repos, `nice -n 10`), FFmpeg `ff-head` avec `tonemap_protoflix`.

**Aperçus (A-3).**
- **Avant :** `fps`, puis zscale et Hable sur l'image 4K entière, puis la réduction en vignette.
- **Après :** `fps`, puis la réduction (`zscale` bicubique), puis `tonemap_protoflix`. Le HLG passe par `trc=hlg`. Le Dolby Vision 5 passe par `trc=dovi` : ses aperçus étaient sautés jusqu'ici ; sans le filtre, il n'en a toujours pas, car des couleurs fausses valent moins que rien. Un FFmpeg sans notre filtre repasse par l'ancienne chaîne (réduite d'abord), puis sans tons.
- **Référence :** `tonemap_protoflix` sur l'image entière, puis `zscale` spline36 jusqu'à la vignette.
- Images clés seules, `-threads 2`, une image toutes les 10 s, 3 passes alternées par chaîne :

| Film (durée, vignette) | Avant | Après | Écart à la référence, avant → après |
|---|---|---|---|
| Forrest 3840×1604 HDR10 (308 s, 320×132, 28 images) | 6,73-6,76 s, 15,9-16,3 s de processeur | **3,40-3,54 s, 3,8-4,0 s** | PSNR Y 52,9 → 49,4 dB, SSIM 0,99795 → 0,99811 |
| Interstellar 3840×2160 HDR10 (726 s, 320×180, 72 images) | 28,2-29,7 s, 69,9-73,3 s | **16,7-17,2 s, 18,3-18,8 s** | PSNR Y 44,1 → 44,9 dB, SSIM 0,99811 → 0,99719 |

- Deux fois plus vite, et quatre fois moins de processeur. Les écarts restent au-dessus de 44 dB des deux côtés : rien de visible sur une vignette de 320 points. Le gain qui compte est ailleurs : le HLG et le DV5 sortent maintenant avec les couleurs de la lecture.
- **Les aperçus déjà faits ne sont pas refaits :** `previewVersion` reste `v1`. Le passer à `v2` referait toute la bibliothèque, SDR compris ; c'est au propriétaire de décider.

**Copie hors ligne (A-4).**
- **Avant :** zscale et Hable sur l'image entière, puis `scale` ; `bwdif` sur toutes les images ; x264 `veryfast` à débit moyen (`-b:v`, plafond à 1,5 fois).
- **Après :** la réduction d'abord (`zscale`), puis `tonemap_protoflix` (HLG et DV5 compris, là où l'aide du filtre le dit). `bwdif` ne traite plus que les images entrelacées. x264 reprend les réglages de la lecture : CRF 15 sous un plafond égal au débit, `subme=3:trellis=1:me=dia:rc-lookahead=20`, et un nombre de fils choisi.
- 2 passes alternées par version, 20 s de repos entre elles. VMAF 3.2.1 contre la référence : notre filtre sur l'image entière, puis spline36 en 720p. Pour Heart : spline36 seul.

| Extrait, qualité « medium » (720p, 3 Mb/s) | Version | Durée | Débit | VMAF moyen | 5 % pires | 1 % pires |
|---|---|---|---|---|---|---|
| Forrest 4K HDR10, 69 s | avant | 428-472 s | 2,97 Mb/s | 92,73 | 83,16 | 82,04 |
| | **après** | **128-213 s** | 3,04 Mb/s | **93,00** | **83,59** | **82,43** |
| | après, plafond à 1,5 fois | 136 s | 4,22 Mb/s | 94,24 | 86,86 | 85,85 |
| Heart 4K SDR, 17 s | avant | 28,2-30,8 s | 3,08 Mb/s | 80,89 | 63,59 | 60,14 |
| | après | 31,5-32,0 s | 3,16 Mb/s | **84,08** | 61,34 | 57,62 |
| | après, plafond à 1,5 fois | 55,6 s | 4,65 Mb/s | 89,61 | 71,55 | 68,24 |
| | après, CRF 18, plafond à 1,5 fois | 56,5 s | 4,66 Mb/s | 89,65 | 71,72 | 68,20 |

- **HDR :** 2,2 à 3,7 fois plus rapide (de 213 s à 128 s entre les deux passes, Zetta étant chaud à la seconde), et meilleur partout à taille égale.
- **SDR :** x264 réglé comme la lecture coûte 4 à 11 % de temps de plus. Le VMAF moyen gagne 3,2 points à taille égale, mais les pires images de Heart perdent 2,3 à 2,5 points. L'ancien débit moyen laissait les passages durs monter jusqu'à 4,5 Mb/s, alors que le plafond est maintenant le débit lui-même.
- Le plafond à 1,5 fois gagne beaucoup (de +1,2 à +10 points sur les pires images), mais le fichier grossit de 40 à 50 % sur un passage dur. Le CRF ne change rien alors : c'est le plafond qui décide. Le choix entre la taille annoncée et les pires images revient au propriétaire.
- Fichiers : `/root/apercus`, `/root/horsligne` sur Zetta ; scripts `apercus.sh`, `horsligne.sh`, `horsligne2.sh`.

## `0105` : un DPB Vulkan à la taille du flux (PLAN-V2 DEC-5, 2026-12-11, soir)

Branche `claude/vulkan-dpb`. Portable Ubuntu, iGPU Vega du Ryzen (RADV) ; décodage HEVC Vulkan, puis `scale_vulkan`, `tonemap_protoflix_vulkan` et `h264_vulkan` (chaîne du serveur), 60 s, une passe seule à la fois. La mémoire est le pic de `drm-total-gtt + drm-total-vram` dans le fdinfo du processus (les `drm-memory-*` doublent les mêmes octets : mes premiers chiffres étaient comptés deux fois).

**Le constat.** Le Vega annonce un DPB dédié sans `SEPARATE_REFERENCE_IMAGES` : FFmpeg crée alors une seule image à couches de `maxDpbSlots` = 17 couches de 4K P010, environ 316 Mo, alors qu'un film en utilise 5 ou 6 (`sps_max_dec_pic_buffering` = 5 pour Forrest). Nvidia (GTX 1080) annonce des références séparées : rien ne change chez lui.

**Essais écartés** (Forrest, même sortie au bit près) : `-frame_queue_size 1` 595 Mo, `-extra_hw_frames 0` 617 Mo, `-async_depth 1` 609 Mo, les trois ensemble 587 Mo, contre 617 Mo. Trop peu.

**`0105`.**
- Le DPB à couches est créé avec le besoin du flux plus une : le maximum de `max_dec_pic_buffering` des SPS, borné par la carte. Les autres codecs gardent le maximum.
- Chaque référence et l'image décodée reçoivent leur propre couche, qu'elles gardent tant qu'elles servent. Le numéro de place dans le tableau DPB de FFmpeg ne sert plus de couche : une image qui attend seulement sa sortie y garde une place, et aux raccords d'un fichier monté, ce numéro dépassait les couches. C'était la faute de la première version : 5 fois « slot 7 beyond the 7 layers » sur Forrest long et Interstellar long, et 715 erreurs sur ce dernier.
- Les listes de références de l'image (`RefPicSet*`) donnent ces couches aussi. Sans elles, la deuxième version décodait sans erreur, mais avec des images fausses : 1 image sur 240 égale au décodeur du processeur.

| Film, 60 s | Sans | **Avec `0105`** | Sortie (md5) |
|---|---|---|---|
| Forrest 4K HDR10 | 617-621 Mo | **416-420 Mo** (−33 %) | 054aaf1bc180, identique |
| Interstellar 4K HDR10 | 763 Mo | **476-500 Mo** (−36 %) | 8dc81312cd32, identique |
| Odyssée HDR10 IMAX | 690 Mo | **427 Mo** (−38 %) | 7efd203c6a46, identique |
| Odyssée DV8 IMAX | 739 Mo | **476 Mo** (−36 %) | 735af8a416bd, identique |
| Heart 4K SDR (mise à l'échelle seule) | 388 Mo | **291 Mo** (−25 %) | f0ccabd71d8d, identique |

Durées : bimodales de 10,8 à 15,6 s des deux côtés, sans lien avec le patch.

**Films entiers** (décodage seul, empreinte de chaque image par `framemd5`) :

| Film | Images | Empreinte, sans = avec | Erreurs sans / avec |
|---|---|---|---|
| Forrest long (montage) | 17 267 | f9bcfa791b70 | 2 540 / 2 540 (raccords du montage, « Could not find ref ») |
| Heart long | — | 154421216522 | 0 / 0 |
| Interstellar long | — | 883bf86a5356 | 0 / 0 |
| Odyssée HDR10 IMAX long | — | ef4a809d7aef | 0 / 0 |
| Odyssée DV8 IMAX | — | 1987f7ac4ebf | 0 / 0 |

Les 10 premières secondes de Forrest et de Heart sont aussi identiques au décodeur du processeur (240/240), avec et sans le patch. Sous Windows (GTX 1080, références séparées), le décodage Vulkan avec `0105` est identique au décodeur du processeur.

**Effet sur le serveur** : la build de FFmpeg change, donc la clé du cache de FFmpeg change aussi.

## Décodage vidéo isolé, Pixel 9 Pro (idée 5 des applis, 2026-12-11)

Pixel 9 Pro, Android 16, sur Wi-Fi. Application téléphone de debug, branche `claude/apps-idees`, partant de fce4fa83. Le `libffmpegJNI.so` arm64 est celui du 2026-11-30, dans `apps/ffmpeg-audio/out`. Le serveur jetable tournait sur Zetta (port 18099), avec ses films d'essai faits par `testsrc2` :
- MPEG-2 720×576 25 i/s à 6 Mbit/s + MP2 ;
- MPEG-4 Part 2 (XviD) 720×400 en AVI ;
- H.264 10 bits 720p 24 i/s ;
- H.264 10 bits 1080p 24 i/s, crf 10, soit 24 Mbit/s et des images clés jusqu'à 199 Ko.

Le serveur donne tous ces films en lecture directe. Chaque lecture dure environ 50 s, depuis le début. La mémoire est le PSS total (`dumpsys meminfo`) lu à 50 s. Les compteurs viennent des `DecoderCounters` de Media3, lus par une sonde de debug jamais commitée. Une propriété de debug (`debug.pf.inapp`, sonde aussi) basculait entre le décodeur dans l'appli et le décodeur isolé, dans le même APK.

**D'abord, ce qui ne marche pas.** La première version faisait dessiner le processus isolé dans la `Surface`, comme l'étude le prévoyait. Android le refuse : « avc: denied { use } … scontext=u:r:isolated_app … tcontext=u:r:hal_graphics_allocator_default … tclass=fd », puis `dequeueBuffer failed` à chaque image, et l'écran reste noir. Le processus isolé écrit donc l'image dans une mémoire partagée (`SharedMemory`), et l'appli la copie à l'écran.

| Film | Décodeur | Images rendues | Perdues | PSS appli | PSS `:ffmpegvideo` |
|---|---|---|---|---|---|
| MPEG-2 PAL | dans l'appli | 1 219 | 0 | 270,3 Mo | — |
| MPEG-2 PAL | isolé | 1 205 | 0 | 261,6 Mo | 78,7 Mo |
| H.264 10 bits 720p | dans l'appli | 1 169 ¹ | 0 | 315,9 Mo | — |
| H.264 10 bits 720p | isolé | 1 164 | 0 | 278,1 Mo | 102,4 Mo |
| H.264 10 bits 1080p ² | dans l'appli | 1 156 ¹ | 0 | 406,4 Mo | — |
| H.264 10 bits 1080p ² | isolé | 1 166 | 0 | 354,2 Mo | 134,8 Mo |
| MPEG-4 Part 2 | ni l'un ni l'autre | 1 222-1 227 | 0 | 248-252 Mo | — |

¹ Ces lectures ont repris à 50 s plutôt qu'au début : 209 et 210 images sautées en rattrapant la reprise, aucune perdue.
² Pour cet essai, les échantillons passaient en morceaux de 64 Ko au lieu de 256 Ko, pour faire passer chaque image clé en plusieurs appels.

Le MPEG-4 Part 2 est décodé par le matériel du téléphone (`c2.exynos.mpeg4.decoder`), dans les deux cas : FFmpeg n'y sert pas sur ce téléphone.

Sauts en lecture isolée, 1080p : trois fois +10 s puis deux fois -10 s depuis les boutons du lecteur. Les images reprennent à la bonne place, aucune perdue. Les 405 images sautées viennent du rattrapage après les sauts.

**Ce que ça dit :**
- Aucune image perdue de plus : l'aller-retour Binder et la copie par la mémoire partagée ne se voient pas, même en 1080p 10 bits.
- L'appli pèse 9 à 52 Mo de moins, mais le téléphone en tout pèse plus : un processus de plus, 79 à 135 Mo de PSS. Une part en est le code partagé d'Android, compté par moitié entre les processus.
- Le gain est la sécurité : FFmpeg ne lit plus le film dans l'appli.

**Pas vérifié :**
- VC-1 : FFmpeg n'en encode pas, et il n'y en a pas sur ce banc.
- La mort du processus isolé en pleine lecture : sans root, rien ne le tue de l'extérieur.
- Android 8.0 : là, l'appli ne déclare plus ces formats au serveur, qui convertit.
- La consommation d'énergie.

## Point 7 du plan V2 : l'écart avec Jellyfin sur la RTX, mesuré en qualité (2026-12-11, soir)

**Conditions.**
- **Machine :** portable Ubuntu (Ryzen 5 5600H, RTX 3050 4 Go, pilote 620.73.04), au repos (charge sous 1 au départ, carte à 37 °C).
- **ProtoFlix :** notre FFmpeg Linux du jour (`~/pfdev/pout`, avec 0103), et les commandes exactes du serveur de main (`banc.test`, `BANC_ARGS=1`, client `web-chromium@1`, 1080p). Le serveur choisit NVDEC, Lanczos, `tonemap_protoflix_cuda` à pic dynamique, puis NVENC `p4` au débit de la source (Forrest 3,50 Mb/s, Interstellar 5,36 Mb/s).
- **Jellyfin :** son FFmpeg 8.1.3 (`jellyfin-ffmpeg8_8.1.3-2-resolute`, copié du paquet de Zetta, déballé sans l'installer).
- **Sa commande est reconstruite**, car son journal du 2026-11-29 a disparu avec la réinstallation du portable. Elle reprend ce que le README en a noté : `scale_cuda` bilinéaire, `tonemap_cuda` bt2390 avec un pic de 100, NVENC `p1` à 8,4 et 8,8 Mb/s, et une image clé toutes les 72 images.
- **Mesure :**
  - 30 s, vidéo seule ;
  - vitesse : 6 passes alternées, la première de Jellyfin écartée (compilation de son code CUDA à froid, 6,3 s) ;
  - qualité : VMAF 3.2.1, chaque sortie comparée à **sa propre chaîne gardée sans perte** (FFV1). On mesure ainsi ce que perd l'encodeur, pas l'écart entre deux courbes de tons, déjà mesuré face à libplacebo.
- Script `rtxjf.sh`, puis `rtxeq.sh` pour les réglages à débit égal ; résultats dans `~/pfdev/rtxjf`.

| 30 s | Débit | VMAF | 5 % pires | 1 % pires | Durée |
|---|---|---|---|---|---|
| Forrest, ProtoFlix (`p4`) | 3,51 Mb/s | 97,20 | 94,36 | 93,57 | 1,81-1,83 s |
| Forrest, Jellyfin (`p1`) | 8,44 Mb/s | 98,65 | 96,80 | 96,09 | 1,53-1,56 s |
| Interstellar, ProtoFlix (`p4`) | 5,36 Mb/s | 98,68 | 95,89 | 95,35 | 2,25-2,28 s |
| Interstellar, Jellyfin (`p1`) | 9,21 Mb/s | 99,05 | 96,85 | 96,07 | 1,93-1,95 s |

**Notre chaîne seule, le réglage de NVENC à débit égal** (3 passes ; la première de chaque série écartée, plus lente) :

| 30 s | `p4` : VMAF · 5 % · 1 % · durée | `p1` : VMAF · 5 % · 1 % · durée |
|---|---|---|
| Forrest à 3,5 Mb/s | **97,20 · 94,36 · 93,57** · 1,82 s | 96,25 · 91,61 · 90,56 · **1,52-1,55 s** |
| Forrest à 8,4 Mb/s | **98,82 · 96,93 · 96,67** · 1,79-1,83 s | 98,73 · 96,66 · 95,90 · **1,53-1,56 s** |
| Interstellar à 5,4 Mb/s | **98,67 · 95,88 · 95,31** · 2,28-2,29 s | 98,44 · 94,49 · 93,57 · **1,93-1,95 s** |
| Interstellar à 8,8 Mb/s | **99,06 · 96,72 · 96,31** · 2,30-2,31 s | 98,99 · 96,36 · 95,70 · **1,96-1,98 s** |

**Ce qu'on en tire.**
- **L'écart de 15 à 18 % avec Jellyfin sur la RTX n'est pas une lenteur de notre chaîne : c'est `p4`.** Notre chaîne en `p1` va aussi vite que la sienne : 1,52-1,56 s contre 1,53-1,56 s sur Forrest, 1,93-1,98 s contre 1,93-1,95 s sur Interstellar. Notre décodage, notre Lanczos et nos tons à pic dynamique ne coûtent rien de visible face à sa réduction bilinéaire et à ses tons fixes.
- **Au même débit que Jellyfin, notre image est égale ou meilleure** : 98,82 contre 98,65 sur Forrest, 99,06 contre 99,05 sur Interstellar. Jellyfin envoie 1,7 à 2,4 fois notre débit pour 0,4 à 1,5 point de VMAF de plus.
- **À notre débit, `p4` vaut son temps** : 0,2 à 0,9 point de mieux en moyenne, et 1,4 à 2,8 points sur les 5 % pires images.
- **Vers 8,5 Mb/s, `p4` ne rend presque plus rien** : 0,07 à 0,09 point de mieux en moyenne, 0,27 à 0,36 sur les 5 % pires, 0,61 à 0,77 sur le 1 % pire, pour 17 % de temps de carte en plus.
- Le serveur passe à `p3` seulement à partir de 12 Mb/s, et en H.264 SDR seulement (`nvidia.go:448`). En novembre, `p3` perdait 0,8 à 2,5 points sur les pires images sous 12 Mb/s, sur huit scènes (« La qualité de p3 et p2 face à p4 »). Deux films ne suffisent pas à baisser ce seuil. Il faudrait refaire ces huit scènes à 6 et 8 Mb/s en `p1`, `p3` et `p4` avant de décider.

### NVENC sur la RTX : réglages, avance, AQ, H.264 et HEVC (2026-12-11, nuit)

**Corrigé le 2026-12-12 :** les qualités du HEVC `p1` ci-dessous sont mesurées avec `-bf 3`, que le serveur 1.3.0 n'envoie pas. Ses durées sont celles d'une sortie 8 bits sans images B. Ce que le serveur envoie vraiment : « NVENC HEVC : les images B », plus bas.

**Conditions.**
- Même portable, même RTX 3050.
- **Qualité :** l'encodeur seul, à partir de notre chaîne gardée sans perte (FFV1 1080p, 30 s : Forrest, Interstellar, Heart). Paramètres communs : VBR, `-maxrate` égal au débit, `-bufsize` deux fois le débit, `-g 72 -bf 3`, `-tune hq`. VMAF 3.2.1 contre cette même chaîne sans perte.
- **Les durées de la grille sont écartées** : deux constructions d'autres sessions tournaient en même temps sur le portable (charge jusqu'à 18). La vitesse est mesurée à part, au calme, sur la chaîne entière du serveur (plus bas).
- Script `nvgrid.sh` ; résultats `~/pfdev/nvgrid.out`.

VMAF moyen / moyenne des 5 % pires (les 1 % pires sont dans le fichier) :

| Débit, film | H.264 `p1` | H.264 `p4` (aujourd'hui) | H.264 `p7` | H.264 `p4` + avance 20 + AQ | H.264 `p7` + avance 32 + AQ + 2 passes | HEVC `p1` | HEVC `p4` | HEVC `p7` + avance + AQ |
|---|---|---|---|---|---|---|---|---|
| 3 Mb/s, Forrest | 96,33 / 92,12 | 96,82 / 92,86 | 96,83 / 92,71 | 95,73 / 92,26 | 95,71 / 92,22 | **97,11 / 93,60** | 97,04 / 93,30 | 96,67 / 93,67 |
| 3 Mb/s, Interstellar | 97,23 / 93,40 | 97,73 / 94,00 | 97,80 / 94,48 | 97,04 / 92,97 | 97,04 / 93,47 | **98,20 / 95,02** | 98,13 / 94,94 | 98,03 / 94,94 |
| 3 Mb/s, Heart | 92,46 / 80,30 | 93,00 / 81,68 | 93,10 / 80,84 | 91,65 / 78,74 | 91,73 / 79,23 | **93,78 / 86,62** | 93,78 / 85,96 | 93,20 / 84,11 |
| 5 Mb/s, Forrest | 97,92 / 95,57 | 98,15 / 95,94 | 98,16 / 96,03 | 97,61 / 95,26 | 97,60 / 95,22 | **98,25 / 96,28** | 98,21 / 96,02 | 97,95 / 95,79 |
| 5 Mb/s, Interstellar | 98,50 / 95,64 | 98,64 / 95,87 | 98,68 / 96,07 | 98,39 / 95,67 | 98,38 / 95,51 | **98,81 / 96,34** | 98,77 / 96,16 | 98,73 / 96,24 |
| 5 Mb/s, Heart | 94,72 / 88,46 | 95,03 / 89,15 | 95,16 / 89,02 | 93,95 / 85,83 | 94,02 / 86,53 | **95,40 / 91,67** | 95,38 / 91,15 | 94,79 / 89,28 |
| 8 Mb/s, Forrest | 98,66 / 96,77 | 98,79 / 96,93 | 98,79 / 96,94 | 98,36 / 96,17 | 98,34 / 96,10 | **98,83 / 97,09** | 98,80 / 96,95 | 98,60 / 96,60 |
| 8 Mb/s, Interstellar | 98,95 / 96,52 | 99,02 / 96,67 | 99,05 / 96,85 | 98,90 / 96,56 | 98,89 / 96,48 | **99,09 / 96,91** | 99,07 / 96,79 | 99,03 / 96,81 |
| 8 Mb/s, Heart | 96,11 / 92,77 | 96,32 / 93,17 | 96,36 / 92,98 | 95,45 / 91,01 | 95,48 / 91,36 | **96,45 / 94,38** | 96,46 / 94,08 | 95,89 / 92,58 |

**Vitesse, chaîne entière du serveur au calme** (`hevcspeed.sh` : NVDEC, Lanczos, nos tons CUDA, puis l'encodeur ; débit de la source, vidéo seule, 30 s, 4 passes alternées, charge 0,6 à 0,9 ; la première passe de `p4` sur Forrest, à 3,41 s, est écartée car à froid) :

| 30 s | H.264 `p4` (aujourd'hui) | H.264 `p1` | **HEVC `p1`** | HEVC `p4` | Jellyfin, sa chaîne (plus haut) |
|---|---|---|---|---|---|
| Forrest | 1,79-1,83 s | 1,50-1,54 s | **1,51-1,53 s** | 1,87-1,89 s | 1,53-1,56 s |
| Interstellar | 2,27-2,28 s | 1,91-1,93 s | **1,89-1,91 s** | 2,35-2,45 s | 1,93-1,95 s |

**Ce qu'on en tire.**
- **HEVC `p1` est le meilleur partout**, et à la vitesse de Jellyfin. Face à notre H.264 `p4` d'aujourd'hui, au même débit :
  - en moyenne, +0,1 à +0,8 point ;
  - sur les 5 % pires images, +0,2 à +4,9 points. Heart à 3 Mb/s passe de 81,7 à 86,6.
  - Heart en HEVC `p1` à 3 Mb/s (93,8 / 86,6) vaut à peu près le H.264 `p4` à 5 Mb/s (95,0 / 89,2), avec 1,2 point de moins en moyenne et 2,5 de moins sur les pires images. **Corrigé le 2026-12-12 :** cette ligne concluait à « environ un tiers de débit en moins », à tort. À VMAF égal (interpolé sur le logarithme du débit, HEVC à 3 et 5 Mb/s), le HEVC `p1` demande 7 à 11 % de débit en moins sur Forrest, 13 à 18 % sur Heart, 19 à 23 % sur Interstellar ; à 5 % pires images égales, 12 à 15 %, 26 à 29 % et 24 %.
  - Il prend 16 à 17 % de temps de carte en moins que notre H.264 `p4` : 1,51 contre 1,81 s, 1,90 contre 2,28 s.
- **En HEVC, `p4` ne rend rien face à `p1`** : de −0,07 à +0,01 en moyenne, et même un peu moins sur les pires images, pour 24 % de temps en plus. Le serveur prend aujourd'hui `p4` pour le HEVC (`nvidia.go:448`).
- **`p7` ne rend rien face à `p4`** : au plus 0,1 point en moyenne, et parfois moins sur les pires images. Faire travailler la carte davantage quand elle est libre est donc écarté.
- **L'avance avec l'AQ spatiale et temporelle baisse le VMAF** de 0,1 à 1,4 point partout. C'est connu : VMAF compte contre l'AQ. CAMBI, la mesure des bandes, n'a pas été passé ici. L'AQ reste à juger à l'œil et au CAMBI, pas au VMAF.

#### Le débit du HEVC `p1` envoyé aux clients (2026-12-12)

Tiré de la grille ci-dessus, sans nouvelle mesure de qualité : le HEVC `p1` entre 5 et 8 Mb/s, interpolé sur le logarithme du débit, face au H.264 `p4` à 8 Mb/s. VMAF moyen / 5 % pires, écart au H.264 :

| HEVC `p1` à | Forrest | Interstellar | Heart |
|---|---|---|---|
| 5,33 Mb/s (un tiers de moins) | −0,46 / −0,54 | −0,17 / −0,25 | −0,78 / −1,13 |
| **6 Mb/s (un quart de moins)** | −0,32 / −0,34 | −0,10 / −0,11 | −0,51 / −0,45 |

- **Débit plein, choix du propriétaire (2026-12-12)** : la part de 75 % ci-dessous est retirée avant la 1.3.0. À 3,75 contre 5 Mb/s, elle perdait 0,17 à 0,54 point en moyenne et jusqu'à 1,17 sur les pires images (Forrest) ; sous 3 Mb/s, rien n'est mesuré.
- **Retenu d'abord, puis retiré** : le serveur donnait au HEVC 8 bits de NVENC trois quarts du débit de son H.264 (`Hardware.HEVCRateShare`), au seuil de 0,5 point du plan. Un tiers de moins le dépasse sur Heart.
- Seulement à partir de Turing (capacité de calcul 7.5 ; l'encodeur de l'Ampere est le même). Le HEVC de Pascal n'a pas d'images B, il n'est pas mesuré : il garde le débit plein, comme le HDR gardé, le HEVC Main 10 SDR, l'iGPU AMD et le Pixel.
- Le point de 6 Mb/s reste à mesurer pour de vrai sur la RTX.
- **Ce que le navigateur annonce** : Chromium 156 (navigateur de l'appli Claude, Windows 11, GTX 1080, pilote de la tour) répond « supporté, fluide, économe » pour `hvc1.1.6.L153.B0` et `hvc1.2.4.L153.B0` en 3840×2160, et `hvc1.2.4.L123.B0` en 1080p, par `MediaSource.isTypeSupported` et `mediaCapabilities.decodingInfo`. Le web y déclare donc le HEVC 8 et 10 bits en 4K. Aucune lecture de bout en bout n'a été faite : il faut un serveur avec NVENC.

### NVENC HEVC : les images B (2026-12-12)

**Ce qui n'allait pas dans la 1.3.0.** La grille d'hier demandait `-bf 3`. Le serveur ne le demande pas, et `p1` seul ne met alors aucune image B (`p2` une sur deux, `p3` deux sur trois, `p4` trois sur quatre). Deux conséquences :
- **en sortie 8 bits**, la 1.3.0 envoie un HEVC `p1` sans images B, moins bon que celui de la grille ;
- **un film HDR vers un appareil qui lit le HEVC 10 bits** part en Main 10 SDR, en `p4` : la vitesse de `p1` n'y vaut rien. Vérifié en vraie lecture.

**Conditions.** Portable (RTX 3050 Laptop, pilote 620.73.04), FFmpeg de la 1.3.0 (`rel130b`). Arguments exacts du serveur (VBR, `-maxrate` au débit, `-bufsize` au double, `-tune hq`, `-delay 0`, images clés forcées), avec et sans `-bf 3`. 30 s par film, 720 images, VMAF contre notre propre chaîne gardée sans perte : c'est l'encodeur seul qui est jugé. Le portable servait à d'autres sessions ; cela ne change pas la qualité. Scripts `~/pfdev/bf8.sh` et `~/pfdev/grid10.sh`, résultats dans les `.out` du même nom. VMAF moyen / moyenne des 5 % pires images.

**8 bits**

| Débit, film | H.264 `p4` | HEVC `p1` sans images B (1.3.0) | **HEVC `p1 -bf 3`** | HEVC `p4` |
|---|---|---|---|---|
| 3 Mb/s, Forrest | 96,67 / 93,11 | 96,17 / 91,95 | **96,95 / 93,46** | 96,92 / 93,33 |
| 3 Mb/s, Interstellar | 97,60 / 93,83 | 97,54 / 92,66 | **98,09 / 94,82** | 98,05 / 94,79 |
| 3 Mb/s, Heart | 92,72 / 82,17 | 92,78 / 85,82 | **93,58 / 87,03** | 93,57 / 86,41 |
| 5 Mb/s, Forrest | 98,12 / 95,88 | 97,79 / 95,03 | **98,19 / 96,20** | 98,17 / 96,03 |
| 5 Mb/s, Interstellar | 98,59 / 95,72 | 98,52 / 95,30 | **98,76 / 96,13** | 98,74 / 96,02 |
| 5 Mb/s, Heart | 94,94 / 89,64 | 95,01 / 91,14 | **95,29 / 91,70** | 95,29 / 91,39 |
| 8 Mb/s, Forrest | 98,78 / 96,85 | 98,59 / 96,57 | **98,81 / 97,00** | 98,80 / 96,91 |
| 8 Mb/s, Interstellar | 99,01 / 96,62 | 98,95 / 96,53 | **99,06 / 96,80** | 99,05 / 96,71 |
| 8 Mb/s, Heart | 96,28 / 93,27 | 96,26 / 93,94 | **96,41 / 94,28** | 96,43 / 94,17 |

**10 bits SDR** (film HDR, nos tons)

| Débit, film | `p1` sans images B | `p1 -bf 3` | `p4` | Débit réel (Mb/s), dans cet ordre |
|---|---|---|---|---|
| 3 Mb/s, Forrest | 96,77 / 92,45 | 97,44 / 93,83 | 97,35 / 93,67 | 3,04 · 3,03 · 2,99 |
| 3 Mb/s, Interstellar | 97,82 / 92,85 | 98,36 / 95,27 | 98,29 / 95,17 | 3,05 · 2,95 · 2,87 |
| 3 Mb/s, L'Odyssée | 93,30 / 84,12 | 93,27 / 84,25 | 93,69 / 84,35 | 3,04 · 3,08 · 3,07 |
| 5 Mb/s, Forrest | 98,33 / 95,64 | 98,57 / 96,71 | 98,49 / 96,45 | 5,06 · 5,07 · 4,97 |
| 5 Mb/s, Interstellar | 98,77 / 95,67 | 98,96 / 96,53 | 98,92 / 96,37 | 5,07 · 4,95 · 4,85 |
| 5 Mb/s, L'Odyssée | 96,67 / 91,21 | 96,49 / 90,60 | 96,71 / 90,43 | 5,04 · 5,14 · 5,13 |
| 8 Mb/s, Forrest | 98,99 / 97,24 | 99,09 / 97,47 | 99,05 / 97,37 | 8,10 · 8,13 · 8,08 |
| 8 Mb/s, Interstellar | 99,13 / 96,90 | 99,21 / 97,14 | 99,19 / 97,01 | 8,00 · 7,95 · 7,73 |
| 8 Mb/s, L'Odyssée | 98,46 / 94,59 | 98,36 / 94,27 | 98,47 / 94,30 | 8,06 · 8,21 · 8,19 |

**10 bits, HDR10 gardé** (VMAF sur du PQ : pour comparer les réglages entre eux seulement)

| Débit, film | `p1` sans images B | `p1 -bf 3` | `p4` | Débit réel (Mb/s), dans cet ordre |
|---|---|---|---|---|
| 3 Mb/s, Forrest | 96,40 / 92,04 | 97,10 / 93,26 | 97,01 / 93,25 | 3,02 · 3,01 · 2,89 |
| 3 Mb/s, Interstellar | 97,57 / 93,94 | 98,11 / 95,61 | 98,02 / 95,55 | 3,01 · 2,89 · 2,73 |
| 3 Mb/s, L'Odyssée | 92,12 / 80,28 | 92,46 / 82,95 | 93,12 / 83,63 | 3,02 · 3,06 · 3,05 |
| 5 Mb/s, Forrest | 98,04 / 95,69 | 98,27 / 96,47 | 98,19 / 96,23 | 5,05 · 5,02 · 4,81 |
| 5 Mb/s, Interstellar | 98,54 / 96,13 | 98,64 / 96,62 | 98,59 / 96,53 | 5,02 · 4,81 · 4,43 |
| 5 Mb/s, L'Odyssée | 96,28 / 90,15 | 96,15 / 90,26 | 96,56 / 90,42 | 5,03 · 5,12 · 5,09 |
| 8 Mb/s, Forrest | 98,73 / 97,04 | 98,85 / 97,35 | 98,76 / 97,17 | 8,06 · 8,05 · 7,82 |
| 8 Mb/s, Interstellar | 98,85 / 96,89 | 98,93 / 97,15 | 98,86 / 97,03 | 8,04 · 7,56 · 6,99 |
| 8 Mb/s, L'Odyssée | 98,26 / 94,03 | 98,18 / 93,88 | 98,32 / 93,90 | 8,04 · 8,21 · 8,18 |

CAMBI (bandes ; moins, c'est mieux), SDR 10 bits à 5 Mb/s, 30 images par film, `p1` / `p1 -bf 3` / `p4` : Forrest 1,21 / 1,05 / 1,04 ; Interstellar 0,34 / 0,28 / 0,27 ; L'Odyssée 1,47 / 1,33 / 1,30. Le HDR gardé n'en a pas.

**Vitesse en 10 bits SDR**, chaîne entière (NVDEC, Lanczos, tons CUDA en P010, encodeur), vidéo seule, 30 s, 3 passes alternées, charge du portable 0,75 à 1,16 :

| 30 s | `p1` sans images B | **`p1 -bf 3`** | `p2 -bf 3` | `p3 -bf 3` | `p4` (1.3.0) |
|---|---|---|---|---|---|
| Forrest | 1,54-1,60 s | 1,78-1,82 s | 1,78-1,80 s | 1,77-1,78 s | 1,94-1,97 s |
| Interstellar | 1,94-1,96 s | 2,18-2,20 s | 2,17-2,18 s | 2,18-2,20 s | 2,46-2,53 s |
| L'Odyssée | 2,05-2,07 s | 2,12-2,15 s | 2,12-2,14 s | 2,11-2,21 s | 2,46-2,46 s |

Les passes en HDR gardé sont écartées : d'autres sessions chargeaient le portable (charge jusqu'à 9,5, durées du simple au triple).

**Vitesse en 8 bits SDR**, même chaîne avec les tons en 8 bits, vidéo seule, 30 s, 5 Mb/s, 4 passes alternées après une passe écartée, portable au calme (charge 0,38 à 0,60), `bf8.sh` :

| 30 s | H.264 `p4` | HEVC `p1` sans images B (1.3.0) | **HEVC `p1 -bf 3`** | HEVC `p2 -bf 3` | HEVC `p4` |
|---|---|---|---|---|---|
| Forrest | 1,78-1,83 s | 1,52 s | **1,69-1,72 s** | 1,70-1,71 s | 1,87-1,90 s |
| Interstellar | 2,29-2,31 s | 1,90-1,94 s | **2,08-2,10 s** | 2,09-2,10 s | 2,38-2,40 s |

Les images B coûtent 10 à 12 % de temps. `p1 -bf 3` reste 6 à 9 % plus court que notre H.264 `p4`, et 10 à 12 % plus court que le HEVC `p4`. Il n'a plus la vitesse de la chaîne de Jellyfin (1,53-1,56 et 1,93-1,95 s, mesurés la veille) : environ 8 à 10 % de plus.

**Ce qu'on en tire.**
- **En 8 bits, `p1 -bf 3` bat ou égale tout le reste.** Face au H.264 `p4`, au même débit : +0,03 à +0,86 point en moyenne, +0,15 à +4,86 sur les pires images. Face au HEVC `p4` : à 0,04 point près en moyenne, et +0,03 à +0,62 sur les pires.
- **Le HEVC 8 bits de la 1.3.0** (`p1` sans images B) est sous notre H.264 `p4` sur Forrest et Interstellar : −0,06 à −0,50 en moyenne, −0,09 à −1,17 sur les pires images. Sur Heart, il reste devant sur les pires images (+0,67 à +3,65).
- **En 10 bits SDR, `p1 -bf 3` vaut `p4`** sur Forrest et Interstellar (+0,02 à +0,09 en moyenne, +0,10 à +0,26 sur les pires). Sur L'Odyssée, il perd 0,11 à 0,42 en moyenne, et de −0,10 à +0,17 sur les pires. Il prend 8 à 13 % de temps en moins.
- **En HDR gardé, `p4` reste** : `p1 -bf 3` perd 0,14 à 0,66 en moyenne sur L'Odyssée, jusqu'à 0,68 sur les pires, et `p4` envoie souvent moins de débit.
- **Avec `-bf 3`, `p1`, `p2` et `p3` se valent** : mêmes scores en 8 bits, même flux vérifié en 10 bits sur deux films, mêmes durées.
- **Retenu** (branche `claude/hevc-images-b`, pas fusionnée) : `p1 -bf 3` pour le HEVC SDR, en 8 et en 10 bits, si la carte accepte les images B. Le serveur l'essaie au démarrage. Sinon (Pascal : la GTX 1080 les refuse ; GTX 1650 TU117, d'après Nvidia) : `p4` sans images B.

**En vraie lecture** (serveur de la branche, client à travers un tunnel SSH) :
- **Navigateur** (Chromium 156 de l'appli Claude, sur la tour) : Heart en 8 bits et Interstellar en Main 10 SDR, convertis en 1080p par la RTX. 69 et 70 images B sur 96 et 96 relevées, aucune erreur, 2 et 3 images perdues au démarrage. Heart : aucune attente en 20 s. Interstellar : cinq sauts de 10 s, reprise en 151 à 170 ms.
- **TV de référence** (HYUNDAI 4K, décodeur Realtek en mode tunnel, application d'essai 0.2.18) : Heart en HEVC 8 bits `p1 -bf 3`, et Interstellar en Main 10 HDR10 gardé (`p4`), en 1080p. Première image confirmée par `OMX_EventOnFirstTunnelFrameReady`, rythme normal, aucune erreur du décodeur. Un saut de 30 s sur Heart : lecture reprise en 0,3 s environ (position relevée toutes les 0,3 s). Le Main 10 SDR n'a pas été essayé sur la TV, qui prend le HDR.
- **Défaut trouvé, pas propre au HEVC** : sauter au bout d'un film converti arrêtait la lecture sur la TV (« Cette lecture s'est arrêtée »). La conversion partait de la dernière image, il n'en restait aucune à encoder, et FFmpeg échouait (`hw_frames_ctx must be set`), en H.264 aussi. Corrigé sur la même branche : elle part au plus tard 2 s avant la fin. Vérifié par l'API sur deux films (deux segments, liste finie, aucune erreur), pas rejoué sur la TV.

## Contrôle du FFmpeg amd64 de la 1.3.0 avant publication (2026-12-12, 01:05-01:30)

**Conditions.** Portable (Ryzen 5 5600H, Vega, RTX 3050 Laptop, pilote 620.73.04). Paquet `ce0561cd62a7fdd8-amd64.tar` (sha256 856265c5…), binaire sha256 2788a518…, comparé au FFmpeg de la 1.2.0 (`base120`, a816602f…), une sortie `framemd5` contre l'autre. Le portable était chargé (une construction de la session N100, charge 5 à 8) : ce contrôle ne donne aucune vitesse. Scripts et sorties : `~/pfdev/rel130` (`rel130.sh`, `rel130b.sh`, `res.txt`).

**Contenu.** Les sources de la construction sont celles de ed70ce92, au README près. Mêmes encodeurs, décodeurs, filtres, accélérations, formats et protocoles que la 1.2.0. Bibliothèques livrées identiques, sauf `libmfx-gen.so.1.2` (moteur Intel, construit ici) : non essayée, il faut une puce Intel.

| Partie | Essais | Résultat |
|---|---|---|
| Décodage processeur (HEVC, H.264, AV1, DV5), 20 s | 8 | identiques |
| Tons du processeur, HDR10 et DV5, 10 s | 4 | identiques |
| Tons + x264, 5 s, 1 fil | 3 | identiques |
| Décodage du son (AAC, E-AC-3, DTS-HD MA, AC-3), pistes entières | 7 | identiques |
| Encodage AAC, stéréo 128k et 192k, 5.1 640k, pistes entières ; plus `-cpuflags sse4.1` et `0` sur deux 5.1 | 24 | identiques |
| RTX : NVDEC, tons CUDA HDR10, H.264 `p4`, HEVC `p1`, HEVC Main 10 SDR `p4` | 19 | identiques |
| AMD, VA-API : décodage, `h264_vaapi`, `hevc_vaapi` | 8 | identiques |
| AMD, Vulkan : décodage (`0105`), tons HDR10 et DV5, `h264_vulkan` | 15 | identiques |
| RTX, tons CUDA en Dolby Vision 5 | 1 | différent de la 1.2.0, comme prévu (table 33³) ; identique à la construction mesurée le 11. Face aux tons exacts : 59,73 / 65,72 / 60,53 dB, les chiffres déjà notés |

- **x264 à 8 fils avec plafond de débit** ne se répète pas d'une passe à l'autre, déjà dans la 1.2.0 : d'où l'essai à 1 fil.
- **« Jamais de pause »** (`0102`, `0103`), `TestKeepUpTrial` de ed70ce92, sur un cœur, cartes cachées, avec un x264 concurrent : la taille baisse en pleine conversion (1920 → 960), sans erreur. La réserve sur une carte n'a pas été rejouée avec ce binaire.
- **Pas essayé ici** : Intel (QSV, VA-API iHD), le treillis AAC choisi pour le N100 sur un vrai N100, `h264_nvenc11`, AMF, un film entier.

**Reconstruction sans `0104`** (même nuit, après 02:02) : `ac4129501bef8d12-amd64.tar` (sha256 f71a7f17…, binaire 0eb24db3…), comparée à la construction ci-dessus avec `rel130c.sh`. Les sources ne diffèrent que par `0104` et le README ; bibliothèques et composants identiques. Essais de 4 à 20 s (AAC 5.1 : pistes entières), sur Forrest, Interstellar, Heart et le film DV5 : **23 sur 23 identiques au bit près** (tons CUDA HDR10 et DV5, H.264 `p4`, HEVC `p1` et Main 10, VA-API, Vulkan, tons du processeur, x264 à 1 fil, AAC 5.1). Sorties : `~/pfdev/rel130/res3.txt`.

## Vieilles machines : un film 4K HEVC sans décodeur matériel (2026-12-11 et 12, nuit)

**Conditions.** Zetta (Samsung 300E, i5-2450M, 2 cœurs et 4 fils, AVX sans AVX2 ; HD 3000 ; GT 520MX sous nouveau, inutilisable). FFmpeg du paquet 1.2.0 (`/opt/pf3d/rel`), plus récent que `ff-head` et `out-9-amd64`, qui n'ont pas les gains du filtre de tons du 2026-12-06. Commandes données par le code du serveur (`TestBanc`), son compris, sortie nulle, sans `-readrate`. Extraits de 32 à 40 s. Vitesses en fois le temps réel.

**La chaleur change tout.**
- **À chaud :** passes enchaînées, 94-95 °C, 2,0 GHz relevés. C'est ce que donne un film entier. Trois passes, la première écartée.
- **Au frais :** départ sous 60 °C avant chaque passe. Une seule passe.

### La chaîne d'aujourd'hui

| Film (4K HEVC) | Hybride 1080p, chaud · frais | Hybride 720p, chaud · frais | Hybride 540p, frais | x264 seul, 720p, chaud |
|---|---|---|---|---|
| Forrest HDR10 | 1,06 · 1,21 | 1,28 · 1,51 | 1,69 | 1,02 |
| Interstellar HDR10 | **0,81** · 0,96 | **1,03** · 1,23 | 1,41 | 0,88 |
| Heart SDR | 1,06 · 1,31 | 1,02 · 1,25 | 1,29 | 0,79 |
| L'Odyssée HDR10 IMAX | 0,53 · 0,62 | 0,62 · 0,73 | 0,79 | 0,50 |

- **Hybride** : le processeur décode, réduit et fait les tons ; la HD 3000 encode (`h264_vaapi`). C'est ce que le serveur choisit sur Zetta.
- **x264 seul** (`BANC_CPU=1`) : une machine sans encodeur. Le serveur s'y limite à 720p et prend `superfast`.

**Où part le temps** (Zetta au frais, départ sous 58 °C, 3 passes dont la première écartée ; son et encodeur exclus) :

| Travail du processeur | Interstellar | Forrest |
|---|---|---|
| Décodage seul (`noref`) | 15,4 s (2,27×) | 16,7 s (2,39×) |
| + réduction en 1080p et passage en P010 | 20,0 s (1,74×) | 20,4 s (1,95×) |
| + tons (aujourd'hui) | 32,1 s (1,08×) | 30,7 s (1,30×) |

Les tons sont le premier poste après le décodage : 12 s sur 32 pour Interstellar, 10 sur 31 pour Forrest. L'Odyssée est à part : son décodage seul ne tient pas (0,83× à chaud).

### Les pistes

**Le décodeur.** À chaud, en 1080p hybride :

| | Sans option | `noref` (le serveur) | `-skip_loop_filter all` | `-skip_frame noref` |
|---|---|---|---|---|
| Forrest, chaîne | 0,99 | 1,02 | 1,08 | 2,30 |
| Interstellar, chaîne | 0,81 | 0,81 | 0,84 | 1,53 |
| Heart, chaîne | 1,02 | 1,06 | 1,12 | 1,76 |
| L'Odyssée, chaîne | 0,54 | 0,54 | 0,66 | 0,53 |
| Forrest, décodage seul | 1,85 | 2,00 | 2,35 | 3,34 |
| Interstellar, décodage seul | 1,85 | 1,91 | 2,07 | 3,04 |
| Heart, décodage seul | 1,25 | 1,31 | 1,40 | 2,14 |
| L'Odyssée, décodage seul | 0,84 | 0,83 | 1,16 | 0,82 |

- **`lowres` : impossible.** Le décodeur HEVC répond « The maximum value for lowres supported by the decoder is 0 ».
- **`skip_loop_filter all` : écarté.** 4 à 6 % de vitesse sur trois films (22 % sur L'Odyssée, qui reste à 0,66×), et l'erreur se propage d'image en image. PSNR des images 1080p avant l'encodeur, 192 images, moyenne puis pire image : Forrest 51,4 et 49,2 dB, Interstellar 55,3 et 53,9, Heart 47,9 et 43,9, L'Odyssée **35,4 et 30,0**. Avec `noref` : 64,7, 74,6, 59,3, et identique sur L'Odyssée. VMAF non mesuré.
- **`skip_frame noref` : écarté.** Il ne reste que 317 images sur 953 (Forrest), 411 sur 832 (Interstellar), 379 sur 769 (Heart) : 8 à 12 images par seconde. L'Odyssée n'a aucune image non référencée : rien à sauter, rien de gagné, là où il le faudrait.

**x264 avec OpenCL : écarté.**
- **Pas essayable ici.** Notre x264 est construit sans OpenCL, et `clinfo` ne liste aucun périphérique sur Zetta.
- **Le plafond du gain, estimé.** OpenCL ne décharge que la pré-analyse. x264 seul, 720p, 2 fils, sur des images déjà prêtes, avec puis sans `b-adapt` ni `scenecut` : 7,8 → 7,3 s (Interstellar) et 7,9 → 7,2 s (Heart) en `superfast`. C'est 0,5 à 0,7 s sur une conversion d'environ 40 s, moins de 2 %. En `veryfast`, sans pré-analyse du tout : 16,2 → 17,5 s et 19,4 → 18,1 s.

**Les fils : pas de gain net.** x264 seul, 720p, décodeur à 4 fils au lieu de 2 : Forrest −4 % de durée, Heart −6 %, L'Odyssée −5 %, Interstellar +1 %, pour jusqu'à 16 % de processeur en plus. x264 à 4 fils en plus : rien.

**Réduire sur la HD 3000** (Heart, SDR) : 30,1 s contre 31,1 s, −3 %. Non retenu : trop peu pour une voie de plus, et l'image n'a pas été comparée.

**La taille de sortie : le seul levier ici.** En 720p, Interstellar repasse le temps réel même à chaud (0,81 → 1,03×). Heart n'y gagne rien, L'Odyssée pas assez.

### Les tons sur une carte Nvidia qui ne décode pas le film (retenu)

**Le manque.** Quand la carte ne décode pas la source, le serveur laissait aussi les tons au processeur, la carte n'encodant que. Le mode hybride ne s'applique pas : il suppose une carte qui sait décoder, mais pleine.

**Deux répartitions essayées :**

| | Tons sur le processeur (avant) | 4K envoyée, réduction et tons sur la carte | **Réduite sur le processeur, 1080p envoyé, tons sur la carte** |
|---|---|---|---|
| RTX 3050, 2 cœurs, HEVC | 9,68 s · 31,1 s | 10,60 s · 27,6 s | **9,18 s · 22,1 s** |
| RTX 3050, 2 cœurs, H.264 10 bits | 6,87 s · 21,7 s | 7,57 s · 19,6 s | **6,46 s · 15,1 s** |
| Zetta, part du processeur, Interstellar | 32,1 s · 118 s | 20,3 s · 76 s | **20,0 s · 75 s** |

(Durée · temps processeur, médianes sans la première passe. RTX : portable Ryzen 5 5600H, `taskset` sur 2 cœurs et 4 fils, 2 fils de décodage, Interstellar 4K HDR10 vers 1080p, 20 s, `h264_nvenc`. Zetta n'a pas de carte utilisable : c'est le travail qui resterait au processeur, sans l'envoi ni l'encodage.)

- **Envoyer la 4K est plus lent que tout faire sur le processeur** quand il a l'AVX2. C'était ma première version : retirée.
- **La réduire d'abord gagne partout** : 5 à 6 % de durée et 29 à 30 % de processeur sur la RTX, 38 % de durée pour la part du processeur de Zetta.

**Dans le serveur** (`nvidiaUploadedTones`) : `zscale`, `format=p010le`, `hwupload`, `tonemap_protoflix_cuda`, NVENC. Seulement pour une source HDR10 ou HLG que la carte ne décode pas, sortie H.264, sans sous-titre incrusté ni désentrelacement. Le SDR et le Dolby Vision 5 ne changent pas.

Le code lui-même, avant et après en alternance, H.264 10 bits 4K HDR10 (que la RTX ne décode pas), médianes de 6 passes :

| | Avant | Après |
|---|---|---|
| 12 fils | 3,77× | **3,97×** |
| 2 cœurs, 4 fils | 2,88× | **3,08×** |

Image : 70,4 dB en moyenne entre les deux chaînes avant l'encodeur, 67,9 dB pour la pire de 240 images. Une première série de ces passes est écartée : une autre compilation tournait sur le portable.

**Pas essayé sur une vieille carte.** Il faudrait :
- **un PC avec une Kepler** (GTX 650 à 780) ou **une Maxwell sans décodeur HEVC complet** (GTX 750 ou 750 Ti, GTX 970 ou 980), et un processeur de la même époque (Core de 2e à 4e génération), sous Linux ;
- **le pilote 470.57 ou plus** : c'est le minimum de `h264_nvenc11`. Pour une Kepler, la branche 470 est à ma connaissance la dernière : à vérifier sur la machine. Notre filtre est en PTX 3.2 pour `sm_30`, la première génération Kepler ; son chargement reste à voir en vrai.

À y mesurer : la durée avant et après, la mémoire de la carte, et si la carte tient les tons en 1080p au temps réel. La GTX 1080 ne répond pas à cette question. Fermi (GTX 400 et 500, GT 520MX) reste exclu : pas de NVENC.

### Ce que le serveur devrait faire

- **Carte Nvidia sans décodeur pour la source :** les tons sur la carte. Fait.
- **Encodeur de la carte, décodage et tons sur le processeur** (Zetta) : 720p pour la 4K HDR10. Le réglage « Jamais de pause » y descend déjà pendant la lecture. Par défaut, le serveur garde 1080p et ne prévient pas : `softwareSpeed` ne sert que sans carte. Choisir 720p dès le départ contredirait le défaut « Toujours la meilleure qualité » : **au propriétaire de décider**. Pas implémenté.
- **L'Odyssée et les films à ce débit :** aucun réglage ne les sauve. Garder une copie en 1080p, faite à l'avance, est la seule réponse.
- **À essayer ensuite :** la même réduction avant l'envoi pour le mode hybride Nvidia, qui envoie encore la 4K. Sur la RTX avec 2 cœurs : 13 % de durée et 20 % de processeur en moins.

**Effet sur FFmpeg :** aucun correctif, la clé du cache de FFmpeg ne change pas.
