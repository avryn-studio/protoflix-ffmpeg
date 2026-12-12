# Plan V2 : notre FFmpeg, aussi loin qu'il peut aller

Version du 2026-12-01. Point de départ : `9.1-protoflix`, celui de la 1.0.0. Ce plan fait suite à `PLAN.md` (étapes A à I, toutes terminées) et reprend les pistes notées dans `docs/architecture/roadmap.md` (« Après la 1.0.0 »).

**But.** La prochaine version de notre FFmpeg doit être plus rapide et plus fidèle, partout où c'est possible. Aucune étape ne doit faire perdre de qualité : elle égale ou elle gagne. Tout est permis pour y arriver, y compris toucher au cœur de FFmpeg (décodeurs, `fftools`, hlsenc, ordonnanceur), ou en faire autre chose qu'un programme lancé une fois par lecture.

**Comment ce plan a été fait.** Quatre lectures parallèles :
- `README.md` relu en entier, soit 4 500 lignes de mesures ;
- le code du serveur qui pilote FFmpeg (`server/internal/transcoding/ffmpeg`, `livetv`, `mediaanalysis/ffprobe`, `platform/mediaexec`) ;
- notre code bas niveau (`filters/`, `codecs/`, les 43 correctifs) ;
- l'état de FFmpeg en amont et des projets voisins au 2026-12-01 (master `n9.2-dev`, x264, x265, SVT-AV1, libplacebo, jellyfin-ffmpeg).

Les défauts de la section 2 ont été revérifiés dans le code. Les commits amont cités viennent d'une recherche sur le miroir GitHub de FFmpeg ; chaque commit doit être relu au moment de le reprendre.

---

## 1. Règles de la V2

Les règles de `PLAN.md` restent : VMAF et SSIM sur 6 scènes, image fixe regardée à 100 %, ΔE ITP pour les tons, ViSQOL et écoute pour le son, 3 passes alternées au calme, repli sans erreur. On y ajoute quatre règles, car l'étude a montré que les mesures actuelles ont des angles morts.

1. **Une mesure des bandes : CAMBI.** Elle est déjà dans libvmaf. VMAF ne voit ni les bandes dans les dégradés, ni l'effet de l'AQ, ni celui du tramage. Plusieurs décisions ont été prises sans pouvoir les juger : `aq-mode`, `psy`, l'AQ spatiale de NVENC (README.md:198, 1010, 2617, 3667). Chaque étape de la section 4 se juge aussi au CAMBI.
2. **Une référence de tons vraiment exacte.** La référence « tons exacts » d'aujourd'hui garde la structure de notre filtre : chrominance au plus proche, pas de tramage, Hable. Elle ne peut donc voir aucun défaut de cette structure. La nouvelle référence se calcule en 4:4:4 flottant : zscale vers RGBF32, courbe exacte, retour avec le bon placement de chrominance. libplacebo reste la seconde référence.
3. **Une porte avant chaque rebase.** Chaque rebase sur une nouvelle version de FFmpeg doit passer :
   - `framemd5` sur les 13 films du Pixel et sur ceux du portable ;
   - checkasm d'un seul tenant ;
   - FATE sans échantillons ;
   - le fuzzing de `fuzz/`.

   Les correctifs s'appliquent sans tolérance de décalage (section 2, D2).
4. **Chaque chiffre est noté** dans `README.md`, avec ses conditions, le jour même, gain ou échec.

---

## 2. Défauts trouvés pendant l'étude : à corriger d'abord

Ces défauts sont petits, mais ils passent avant le reste : une V2 « exceptionnelle » ne part pas avec des défauts connus.

| # | Défaut | Où | Effet | Correctif |
|---|---|---|---|---|
| D1 | **0015 jette un paquet qui porte un SPS, un PPS ou un VPS** en plus d'une tranche non référencée. La boucle ignore les NAL de paramètres et ne regarde que les tranches. | `patches/0015…` (lecture des NAL, `return vcl`) | Après un saut, des images peuvent être décodées avec un PPS périmé, si la mise à jour n'était que dans ce paquet. C'est rare, mais ce serait une image fausse. | `return 0` dès qu'une NAL de paramètres est présente : 7 et 8 en H.264, 32 à 34 en HEVC. Ajouter le cas au fuzzing `preroll_fuzz.c`. Utiliser aussi `AV_PKT_FLAG_DISPOSABLE` quand le démultiplexeur le pose. |
| D2 | **Les correctifs s'appliquent avec une tolérance de 2 lignes** (`patch -p1` sans `--fuzz=0`) | `build.sh:287`, `fuzz/decoders.sh` | Au rebase, un morceau peut s'appliquer au mauvais endroit sans aucune erreur. | `patch --fuzz=0`, ou `git apply --3way --whitespace=error` |
| D3 | **CUDA `dynamic=1` : `cuStreamSynchronize` à chaque image** | `filters/vf_tonemap_protoflix_cuda.c:256` | La chaîne NVDEC → réduction → tons → NVENC s'arrête à chaque image. C'est une cause possible d'une partie de l'écart avec Jellyfin sur la RTX (7 à 13 %). | Lire la mesure avec une image de retard, comme le fait déjà le filtre Vulkan (`vf_tonemap_protoflix_vulkan.c`, histogrammes doublés) |
| D4 | **Pas de `-ar` sur l'AAC de la lecture.** Une source à 88,2, 96 ou 192 kHz part telle quelle. | `transcoding/ffmpeg/ffmpeg.go` (`Args`), `convert.go` | À 88,2 ou 96 kHz, l'AAC encode à une fréquence pour laquelle il n'est pas réglé (la méthode `nmr` est faite pour 48 kHz) et dépense du débit pour rien. À 192 kHz, l'encodeur AAC refuse la fréquence. | `-ar 48000` au-delà de 48 kHz, ou `aresample=48000` dans le filtre de mélange. À vérifier sur un FLAC à 192 kHz. |
| D5 | **Un Dolby Vision profil 8 sans VUI (`UNSPECIFIED`) serait remis en forme comme un profil 5** | `vf_tonemap_protoflix_dovi.h:116-120`, `vf_tonemap_protoflix.c:967` | Couleurs fausses sur un remux sans VUI. | Distinguer les profils par celui du RPU, ou par l'`AVDOVIDecoderConfigurationRecord` du flux. Ajouter un germe au fuzzing `dovi.sh`. |
| D6 | **0020 : si `hls_init_time` > `hls_time`**, le deuxième segment est minuscule | `patches/0020…` | Cette combinaison n'est pas utilisée aujourd'hui (1 s, puis 2 s), mais elle reste possible. | Borner avec `FFMAX`, ou refuser la combinaison. |
| D7 | **Décalage à gauche de vecteurs signés** (`kf<<23`) : comportement indéfini en C | `vf_tonemap_protoflix.c:444, 544, 761` | Aucun effet aujourd'hui. Un compilateur futur peut en tirer parti. | Passer en vecteurs `uint32`. Vérifier sous UBSan (`tone.sh` et `dovi.sh` n'ont pas été relancés sous UBSan, README.md:3636). |
| D8 | **0050 : lectures jusqu'à 2 pixels au-delà du bloc** (groupes de 2 et de 4, passe `hv`) | `patches/0050…:373` | En général dans la marge des lignes, mais à prouver. | ASan sur une image de largeur exacte, sans marge. Vérifier aussi que 0050 reste sous la garde `have_neon`, pour que la référence C de checkasm reste du C. |
| D9 | **À vérifier dans 0029** : le tableau `bp` de `nmr_solve` doit être local, puisque les deux treillis d'une paire tournent en même temps. Dans 0030, `window_pair` ne doit écrire que l'état de son canal. | `patches/0029…`, `0030…` | Si ce n'est pas le cas, une course sur la paire stéréo. | Relecture du code, puis TSan sur un AAC 5.1. |
| D10 | **`-skip_loop_filter noref` a été retenu en novembre (1 à 3 %) mais n'a jamais été branché** | README.md:81, 171 ; aucune trace dans `server/` | Gain promis jamais touché. | À revalider (section 4, DEC-1), pas à brancher tel quel : la mesure de l'époque n'était qu'au SSIM. |
| D11 | **Documentation** : les correctifs 0036 à 0039 et 0042 à 0049 sont cités (README.md:4045) mais ne sont pas dans `patches/`. Le « Reste à faire » est en partie périmé. | `README.md` | Pistes perdues. | Dire où ils sont (abandonnés, ou numéros réservés). Mettre à jour la liste. |
| D12 | Divers, sans effet sur l'image : du code mort (`rcp_avx2`, `sqrt_avx2`, `sqrt_c`, la table `oetf` de 256 Ko allouée même quand le gamma est calculé) ; un cache de 64 imports VA-API jamais vidé (0024). | filtres, 0024 | — | Nettoyer. Pour 0024, comparer l'identité du BO et pas seulement le format, le pas et le modificateur. |

---

## 3. Où en est-on

### Où va le temps
Profil de la chaîne processeur complète, portable Ryzen 5 5600H (README.md:4050) :

| Étape | 4K HDR10 → 1080p | 4K SDR → 1080p |
|---|---|---|
| x264 | 45,8 % | 46,3 % |
| décodage HEVC | 34,7 % | 42,5 % |
| `tonemap_protoflix` | 6,8 % | — |
| `zscale` | 4,9 % | 2,7 % |
| son | 0,6 % | 0,7 % |
| le reste (ordonnanceur, démultiplexage, HLS) | < 0,3 % | < 0,3 % |

Sur les autres machines, la limite est ailleurs :
- **Zetta, sans AVX2** : les tons font 22 % du processeur. Le décodeur HEVC sort 168 à 171 Mpx/s là où il en faudrait environ 200.
- **RTX** : NVDEC fait 85 à 87 % de la chaîne, et la mémoire de la carte fixe le nombre de spectateurs.
- **N100** : son moteur vidéo est occupé à 97-98 %.
- **Pixel 6** : la puce MFC donne le rythme.

Le cadre de FFmpeg ne coûte rien : aucune image n'est copiée entre décodeur, filtres et encodeur.

### Où nous sommes derrière
- **Processeur seul**, 4K SDR (Heart) : 15 à 19 % derrière Jellyfin sur les 30 s. Nous encodons au triple du débit (CRF 15 plafonné contre CRF 23). C'est un choix de qualité, pas un défaut de vitesse : avec les réglages de Jellyfin, notre FFmpeg va plus vite que le sien. **Réduit le 2026-12-12** : x264 plus léger à image égale ou meilleure, 25 → 8 % de retard sur le portable, 32 → 12 % sur le N100 (commandes rejouées à la main ; README, « Heart sur le processeur »).
- **RTX** : 7 à 13 % derrière Jellyfin sur les 30 s. Jellyfin utilise `p1`, une réduction bilinéaire et des tons figés ; nous utilisons `p4`, Lanczos et le pic mesuré, plus la synchronisation D3.
- **AAC** : il prenait 1,4 fois le processeur de libfdk. Depuis `0111` (2026-12-12), 0,57 à 0,63 fois sur le N100.
- **Tons** : deux scènes d'Interstellar sont à 31-35 dB face à libplacebo. `tonemap_vaapi` (UHD 750) est trop sombre, à 27-28 dB.

### Ce qui ne se refait pas
Voici ce qui est déjà essayé et écarté (le détail est dans le README). Le reprendre demande une condition nouvelle.

| Essai | Condition qui justifierait de le reprendre |
|---|---|
| `skip_loop_filter bidir/all` | — |
| Réduction fusionnée | — |
| swscale actuel à la place de zimg | Seulement le **nouveau** swscale (section 4, AMONT-4) |
| `probesize` borné | — |
| Lectures groupées en AVX2 | Zen 4 et Zen 5 en AVX-512 jamais mesurés |
| `aq-mode=3`, `psy=0`, AQ spatiale NVENC | Une mesure des bandes (CAMBI) |
| `rc-lookahead` 15 et 30 | — |
| CRF 16 et 18 | — |
| VBV 3× et 4× | — |
| NVENC `p1`/`p2`, `p3` sous 12 Mb/s | Une carte plus récente |
| `compression_level` AMD | — |
| `low_power` sur l'UHD 750 | HuC présent |
| OpenCL sur AMD | — |
| libplacebo Vulkan sur AMD | — |
| Opus | Clients HLS fMP4 récents (section 4, SON-5) |
| `aac_nmr_speed` 1-4 | **Rouvert et retenu** le 2026-12-12 : 4 par défaut (`0111`) |
| Vectoriseur de GCC 12 | amd64 **jamais mesuré** (section 4, BUILD-1) |
| `-async_depth 1` | — |
| 0081 | — |
| Réécriture du Lanczos CUDA | Plus de conversions sur une carte plus large |

---

## 4. Le plan, axe par axe

Chaque piste a un identifiant, la preuve qui la motive, le gain attendu et la manière de la juger. Les priorités (P1 à P3) sont reprises en section 5.

### Q. Qualité d'image : les tons et le passage en 8 bits

C'est le gisement le plus grand. Le code SIMD est déjà soigné ; la marge est dans ce qu'il calcule.

**Q-1. Tramage du passage de 10 à 8 bits (P1).** La sortie de nos tons est arrondie (`+0,5`, puis troncature) sans aucun tramage, en CPU, CUDA et Vulkan (`vf_tonemap_protoflix_template.c:185`, `241-244` ; `.cu` ; GLSL). Or les tons compriment les hautes lumières et raidissent donc les dégradés : c'est là que les bandes apparaissent. Le G2D du Pixel tramait déjà (0011), si bien que l'image n'est pas la même d'une machine à l'autre.
- **À faire** : un bruit bleu statique de 64×64 (ou un Bayer 8×8), d'amplitude ±0,5 LSB, ajouté avant la troncature à la place du +0,5. Il doit être statique : un bruit temporel coûterait du débit à x264. Coût : une lecture et une addition par vecteur.
- **Juger** : CAMBI, VMAF, débit à CRF 15 (le tramage peut coûter du débit), image à 100 % sur les ciels et les noirs.
- **Même chose** pour `zscale` quand il passe seul de 10 à 8 bits sans tons : `dither=error_diffusion` ou `ordered`, à mesurer.

**Q-2. Placement de la chrominance (P1).** À l'entrée, la chrominance est prise au plus proche (`DUPLO`, template:214). À la sortie, elle est moyennée en boîte 2×2, ce qui la place au centre (template:234-237). L'image garde pourtant l'étiquette de placement de l'entrée, souvent « left » (`av_frame_copy_props`, `vf_tonemap_protoflix.c:1039`). Le lecteur décale donc la chrominance d'un demi-pixel, d'où des bords colorés baveux.
- **À faire** : interpoler la chrominance à l'entrée (`(c[k]+c[k+1])/2` sur les colonnes impaires) ; à la sortie, un filtre [1 2 1]/4 horizontal pour un vrai placement « left », ou bien l'étiquette `chroma_location=center`.
- Même défaut dans le noyau CUDA et le shader Vulkan.
- **Juger** : la nouvelle référence 4:4:4 (section 1, règle 2), PSNR et SSIM de la chrominance, et les bords rouges et bleus à l'œil.

**Q-3. Gamme de couleurs BT.2020 → BT.709 (P1).** Les canaux hors gamme sont écrêtés un par un à [0, 1] (template:157-169), ce qui déplace la teinte des rouges et des verts saturés. C'est une cause probable des 31-35 dB d'Interstellar à 50 s et 110 s (README.md:2799).
- **À faire** : désaturer vers la luminance avant l'écrêtage, `c' = Y + (c−Y)·Y/(Y−min)` quand `min < 0` : une division, sans branche. Ensuite, essayer un mappage perceptif dans ICtCp, comme le mode « perceptual » de libplacebo.
- **Juger** : ΔE ITP sur les scènes saturées (néons, ciels, peaux), face à libplacebo.

**Q-4. Une courbe en table, interchangeable (P1, vitesse et qualité).** Les indices `ri`, `gi` et `bi` sont déjà des codes PQ entiers (template:152-154). Une table du gain indexée par `max(ri, gi, bi)` (8 193 flottants, recalculée seulement quand le pic change) remplace le polynôme de Hable et la division (template:163-166).
- **Gain** : la division disparaît (à mesurer face à `vdivps`), et surtout la courbe devient libre sans rien coûter.
- **À essayer avec elle** : la BT.2390 (EETF d'Hermite en PQ, celle de Jellyfin et du G2D du Pixel) et la spline de libplacebo, face à notre Hable. Hable donne le blanc diffus de 100 nits à environ 62 % du signal pour un pic de 1 000 : les tons moyens sont sombres.
- **Juger** : en aveugle sur les 6 scènes, avec ΔE ITP face à libplacebo.
- **Option** : la courbe appliquée à un mélange de la luminance et de la composante la plus forte (piste du README.md:2799).

**Q-5. Pic dynamique : attaque rapide, descente lente (P2).** La moyenne glissante est symétrique, sur 20 images (`vf_tonemap_protoflix.c:1007-1022`). Une explosion qui ne fait pas sauter la moyenne de plus de 0,08 reste écrêtée pendant une vingtaine d'images.
- **À faire** : une attaque en 3 ou 4 images quand le pic monte et une descente lente, comme les seuils haut et bas de libplacebo.
- **Juger** : les séquences d'explosions et de flashs, à l'image.

**Q-6. Les métadonnées plutôt que la mesure (P2, vitesse et qualité).**
- **Garde-fou sur le MaxCLL** : il est préféré au mastering (`:868-877`), mais il est souvent faux. S'il est sous la moitié du pic de mastering ou au-dessus du mastering, prendre le mastering.
- **DV 8.1** : utiliser le niveau L1 du RPU en dynamique, comme on le fait déjà pour le DV5. C'est moins cher et plus juste que la mesure, qui coûte 4 à 16 % du filtre.
- **HDR10+ (ST 2094-40)** : ses métadonnées par scène quand elles existent.
- **Après un saut** : l'état dynamique repart de zéro. Le serveur pourrait fournir un `init_peak=` à partir de pics de scène précalculés à l'analyse.

**Q-7. Même unité pour HLG et PQ (P2).** Le HLG reste en unité 100, le PQ dynamique est en 203 (`:1026`) : la luminosité n'est pas la même d'un format à l'autre. À aligner, puis à comparer à libplacebo.

**Q-8. Notre courbe partout (P2).**
- **UHD 750** : notre courbe Vulkan, sans copie, à la place de `tonemap_vaapi` (27-28 dB, trop sombre). Sur le N100, elle allait même plus vite (6,22× contre 6,04×, README.md:1779). Non mesurée sur l'UHD 750.
- **Pixel 6** : notre courbe NEON pour le HDR10, à la place de la BT.2390 du G2D, jamais comparée à libplacebo. Elle coûte du processeur (12-13 s contre 7,7 s pour 30 s de film) : à décider sur mesure, peut-être seulement avec un seul spectateur.
- **HLG et DV5** en CUDA et en Vulkan : jamais mesurés face à libplacebo (README.md:2844).

**Q-9. La réduction sur les cartes (P2).** `scale_vulkan` est bilinéaire ; le Lanczos CUDA avait rapporté de +2,4 à +5 VMAF après encodage (README.md:1232-1240).
- **À faire** : Lanczos ou spline dans le shader Vulkan, de préférence fusionné à celui des tons (une lecture, une écriture).
- **Côté processeur** : spline36 à la place du bicubique, à mesurer au même coût grâce au chemin rapide de 0070.

**Q-10. HEVC Main 10 en SDR (P2).** Pour les clients qui lisent le HEVC 10 bits, sortir des tons en P010, sans quantification à 8 bits. Il n'y a plus de bandes à traiter, et le codage est un peu plus efficace en 10 bits. Concerne NVENC, VA-API, QSV et Vulkan ; le serveur choisit selon le profil annoncé par le client.

**Q-11. Les réglages d'encodeur, jugés aux bandes (P2).** Une fois CAMBI au banc, rejuger :
- `aq-mode`/`aq-strength` d'x264 (`aq-strength=0.6` donnait +1,4 sur les pires images de heart-50, README.md:3668) et `psy-rd` ;
- l'AQ spatiale de NVENC ;
- `-tune film`/`grain` sur les sources granuleuses.

**Q-12. Grain (P3).** En AV1 (section E), la synthèse de grain de SVT-AV1 ou d'un encodeur matériel qui la sait. En H.264 et HEVC, il n'y a pas de synthèse côté client : garder le grain par l'AQ et `psy`, ou un débruitage très léger avant l'encodage. À juger à l'œil uniquement.

### DEC. Décodage : 35 à 87 % du temps selon la machine

**DEC-1. `-skip_loop_filter noref`, revalidé (P1).** Il avait été retenu pour 1 à 3 % de gain au SSIM, puis jamais branché (D10). À revalider au VMAF et au CAMBI avec 0040, 0041 et le WPP, puis à brancher côté serveur.

**DEC-2. Reprendre de FFmpeg master (P1)** :
- `e689cc63f`, IDCT HEVC 16×16 et 32×32 en x86 qui saute les colonnes nulles : −2 à 3 % de cycles au décodage annoncés ;
- `d20993326`, tranches indépendantes d'une même image en parallèle : ×1,9 à 8 fils, au bit près. Il ne sert qu'aux flux à plusieurs tranches (TNT, IPTV), donc à la TV en direct ;
- `4d218e16d`, transferts CUDA en mémoire verrouillée : +5 à 10 % sur les `hwupload`/`hwdownload` CUDA (mode hybride, désentrelacement).

**DEC-3. Finir 0040 et 0041 en x86 (P2).** README.md:3801 :
- filtre de blocs luma 10 bits en AVX2, environ 2 % (le numéro 0042 était réservé) ;
- SAO sans copie du bloc, environ 1 % ;
- vraie prédiction pondérée en AVX2 ;
- dans 0041, ne précharger que les blocs d'au moins 16×16 : le préchargement coûte 1,6 % sur Heart 8 bits du Ryzen.

**DEC-4. ARM (P2).** Ce lot compte dès que le Pixel ou un serveur ARM décode sur le processeur (README.md:3853 ; numéros 0052 à 0059 libres) :
- `deblocking_boundary_strengths` et `hls_filter` en NEON, 6 à 7 % ;
- la seconde passe `hv` ;
- l'intra et la DST 4×4 HEVC 10 bits ;
- la chrominance H.264 10 bits.

**DEC-5. Mémoire des cartes = nombre de spectateurs (P1 sur Nvidia).**
- **NVDEC** : environ 23 surfaces 4K de 25 Mo chacune par décodage. `-extra_hw_frames 0` n'y change rien : il faut toucher `nvdec.c` et dimensionner au DPB réel du flux. Le MFC, passé de 20 à 10 tampons, avait libéré 240 Mo.
- **DPB Vulkan sur AMD** : environ 560 Mo de GTT par conversion 4K.
- **0080 (`-frame_queue_size 1`)** sur les chaînes CUDA et Vulkan : il ne sert aujourd'hui qu'à VA-API (−17 à 26 Mo).
- **Juger** : nombre de spectateurs tenus, à image identique au bit près.

**DEC-6. Décodeurs matériels inutilisés (P2).**
- AV1, VP9 et MPEG-2 sur NVDEC : seuls H.264 et HEVC sont essayés (`nvidia.go:122-176`).
- `av1_bigocean` (0013) n'est pas branché dans `gs101Decoder`.
- Il faut des échantillons de démarrage comme `av1Sample`.

**DEC-7. Décodage synchrone au démarrage (P3).** L'API de 9.0 (`AV_CODEC_RECEIVE_FRAME_FLAG_SYNCHRONOUS`) retire le délai du frame threading. À essayer sur les premières images seulement, pour le premier segment, puis passer au frame threading.

### F. Filtres, bas niveau

**F-1. Tons CPU.**
- Q-4 : la courbe en table.
- **DV5** : une table de 1 024 entrées par composante et par image, indexée par le code 10 bits brut, à la place de l'évaluation de tous les morceaux pour chaque voie (template:89-111). Pour les morceaux MMR, choisir les coefficients par `vpermps`.
- **NEON en fp16** (ARMv8.2 : X1, A76 et A55 du Pixel 6, RK3588, Pi 5) : 8 voies pour la matrice, la courbe et le gamma. PQ et HLG restent en fp32. À mesurer : le passage à 8 voies avait déjà causé des débordements de registres.
- **N100 (Gracemont)** : un registre ymm y est découpé en 2×128 et les lectures groupées sont lentes. Comparer les chemins SSE4.1 et AVX2 sur la machine.
- Mesure du pic fusionnée au passage des tons, avec une image de retard : 0,6 % de la chaîne, faible priorité.

**F-2. 0070, la moitié exacte de `zscale`.**
- **NEON** (`vmull_s16`/`vmlal_s16`) : aujourd'hui, l'ARM retombe sur zimg (0070:468).
- **AVX-VNNI** (N100, Alder Lake) et **AVX512-VNNI** (Zen 4, Ice Lake et après) : `vpdpwssd` fusionne la multiplication et l'addition.
- **Colonnes d'abord, dans un anneau de 8 lignes** : chaque ligne d'entrée n'est lue qu'une fois, contre 2,5 à 4 lectures depuis le L2 aujourd'hui. La réduction est limitée par la mémoire.
- **Rapport 1/3** (4K → 720p, la sortie de Zetta, où `zscale` coûte +6 s de processeur pour 10 s de film), ou un polyphasé SIMD général.

**F-3. Fusionner réduction et tons, sur le N100 seulement (P3).** Jugé à 0,75 % sur le Ryzen. Mais l'image intermédiaire (4,6 Mo) ne tient pas bien dans les 6 Mo de L3 du N100. Il y a aussi un bonus de qualité : les tons liraient l'intermédiaire de 14 bits sans arrondi à 10 bits avant une opération non linéaire. À mesurer avant de décider.

**F-4. CUDA (P1, avec D3).**
- Calculer le gamma (`ex2.approx(lg2.approx(x)/2.4)`, des fonctions internes de clang sans libdevice) au lieu de lire une table de 256 Ko qui ne tient pas dans le L1 : 12 lectures par fil vont aujourd'hui jusqu'au L2.
- Lire la luma par `ushort2`/`uint` et écrire par `uchar2`, au lieu d'un octet à la fois.
- Un noyau par mode : le code DV gonfle les registres du noyau PQ.
- `DoviMap` en `__constant__`.
- Mesure du pic : histogramme en mémoire partagée et réduction par warp. L'atomique 64 bits sur une seule adresse sérialise tout.

**F-5. Vulkan (P2).**
- `mode` en *specialization constant* plutôt qu'en push constant : moins de registres, plus d'occupation sur RADV.
- 4 à 8 échantillons par invocation pour la mesure.
- La mesure et les tons dans le même command buffer.

### SON

- **SON-1 (P1)** : D4, l'AAC à 48 kHz au plus.
- **SON-2 (P2)** : livres de codes 1 à 6 vectorisés **au bit près**, en traitant 4 quadruplets en parallèle dans le même ordre de sommes (`aacenc_cost_protoflix.c:76-94`, aujourd'hui scalaire). Restent aussi l'échappement (24 %) et la passe avant (20 %) sur ARM.
- **SON-3 (P2)** : le vectoriseur fichier par fichier sur l'AAC (`#pragma GCC optimize("tree-vectorize")`). Il donnait −3 % sur le Pixel sans toucher x264. Voir aussi BUILD-1.
- **SON-4 (P3)** : le pool de 0028. `work` et `done` sont sur la même ligne de cache que `fn`, `priv` et le mutex : aligner chacun sur 64 octets. Faux partage mineur sur `NMRCurveJob.ncand`.
- **SON-5 (P3)** : Opus, à revoir pour les clients HLS fMP4 récents (Chrome, Firefox, Android, Safari récent). C'est libopus 1.6, pas l'encodeur Opus de FFmpeg, qui reste expérimental. Il n'a pas été retenu en novembre : à reprendre seulement si ViSQOL et l'écoute le placent devant l'AAC `nmr` au même débit.
- **SON-6 (P2, serveur)** : la TV en direct encode son AAC stéréo sans limiteur ni mélange de la voix centrale, contrairement à la lecture. Risque d'écrêtage sur l'AC-3 5.1 : appliquer le même filtre.

### E. Encodage

**E-1. En-têtes NVENC 12.2, ou 13 (P1 sur Nvidia).** Avec les en-têtes 11.1, FFmpeg n'a pas `av1_nvenc` (le type `NV_ENC_PIC_PARAMS_AV1` vient du SDK 12). Il n'a pas non plus le tuning UHQ, le niveau de lookahead ni le filtre temporel (12.2), ni le H.264 10 bits (13.0).
- 11.1 avait été choisi pour les vieux pilotes (470.57 et après) ; 12.2 demande le 550, 13.0 le 570.
- **À trancher** : deux constructions, ou un FFmpeg construit avec les en-têtes récents qui retombe proprement quand le pilote est trop vieux. Le serveur sait déjà essayer l'encodeur au démarrage.
- **Juger** : UHQ et filtre temporel à VMAF et CAMBI égaux. Ils pourraient refermer l'écart de vitesse avec Jellyfin sans perdre d'image.

**E-2. Sortie AV1 (P2).**
- `av1_vaapi` et `av1_qsv` sur Arc, Meteor Lake et après, et RDNA3 ; `av1_nvenc` sur Ada et après (E-1).
- Aucun encodeur AV1 n'est dans `FF_ENCODERS` aujourd'hui. Le N100 n'encode pas l'AV1.
- C'est l'étape C de `PLAN.md`, jamais faite faute de machine : il faut une Arc ou une RTX 40.

**E-3. SVT-AV1 4.3 sur les gros processeurs (P3).** Presets 10 à 12, contrôle de débit temps réel (4.2), −10 % de temps et un palier SSE4.1 en 4.3. Seulement là où x264 a beaucoup de marge, et à comparer à x264 à débit égal.

**E-4. x264 (P2).**
- **Vérifier `trellis=1` sur un Intel à hyperthreading, au calme** : l'effondrement d'x264 venait de `trellis_coefn` (README.md:146), et le réglage actuel n'a jamais été mesuré dans ces conditions.
- **La première seconde à 12 fils** : `rc-lookahead=20` y perd jusqu'à −0,96 VMAF (inter-10). Essayer `vbv-init`, ou moins de fils pour le premier segment.
- **Les sources très détaillées** : le plafond de débit (feuille de route) se revoit à qualité **perçue** égale, avec CAMBI et l'image. Le refus de « perdre de la qualité » s'applique ici en premier.
- x264 n'a plus d'activité depuis septembre 2025 : rien à attendre de l'amont.

**E-5. HEVC sur le processeur (P3).** x265 4.3 ne sert aujourd'hui qu'au test de démarrage. Il n'est utile que pour le HDR gardé sur un gros processeur, à mesurer.

### P. FFmpeg comme service, et non plus un programme par lecture

C'est le changement le plus profond, et celui qui touche le plus FFmpeg lui-même. Aujourd'hui, chaque lecture et **chaque saut** lancent un processus neuf. Chaque fois, il faut ouvrir le conteneur, lancer `find_stream_info`, initialiser VA-API, CUDA ou Vulkan, copier les caches de shaders, ouvrir l'encodeur et produire le premier segment. « Jamais de pause » relance aussi un processus, ce qui coûte environ 5 s en 4K HEVC.

**P-1. Les segments annoncés sur `-progress` (P1, petit).** hlsenc écrirait `segment=<n> duration=<d> start_pts=<p>` et `init=<nom>` à la fermeture de chaque segment, plus le DTS source du premier paquet. Le serveur arrêterait de surveiller le disque toutes les 5 ms (`manager.go:527-565`). Avec P-2, la sonde `firstFrame` disparaîtrait aussi.

**P-2. Un saut en copie aligné sur l'image clé, et annoncé (P1).** Une option de fftools : partir de l'image clé ≤ t, couper l'audio converti au DTS de cette image clé et annoncer l'instant. Elle remplace le montage `alignAudio` (`-copyts`, `-output_ts_offset`, double `aresample` à `first_pts`) et le second processus `firstFrame`, qui coûte environ 145 ms en 4K.

**P-3. Paramètres de flux fournis par l'appelant (P2).** Le serveur connaît déjà les flux : une description JSON produite par l'analyse, passée à FFmpeg, permettrait `-skip_find_stream_info`. Il faut garantir les mêmes instants de décodage : en novembre, borner l'analyse avait changé la sortie du H.264 (README.md:2263). Il s'agit de **fournir** les paramètres, pas de couper l'analyse.

**P-4. Un FFmpeg qui dure (P2, gros chantier).** Un processus qui reste en vie et que le serveur pilote par un canal : `open <fd>`, `seek <t>`, `set_size`, `set_bitrate`, `pause`.
- **Ce qu'il garde** : les contextes matériels, les shaders compilés et l'encodeur.
- **Ce qu'il apporte** : un saut sans réinitialisation, et le changement de définition de « Jamais de pause » sans relance, par une nouvelle IDR et un nouvel init fMP4 dans hlsenc.
- **Ce qu'il faut garder** : le confinement (Landlock, seccomp) et le lanceur ; l'ADR 0010 a écarté cgo, pas un enfant qui dure.
- **Avant de s'engager** : mesurer ce que coûte vraiment un redémarrage sur chaque chemin.

**P-5. Un décodage, plusieurs sorties (P2).** `split` vers plusieurs encodeurs et plusieurs sorties HLS, avec des images clés communes. Cela sert à :
- deux spectateurs du même film à la même définition ;
- préparer à l'avance l'échelon plus bas de « Jamais de pause » ;
- de futures variantes ABR.

Il faut un hlsenc fMP4 multi-variantes solide avec `hls_init_time`.

**P-6. Libérer les surfaces en pause (P2).** Sur SIGTSTP, ou sur une commande de P-4 : vider les surfaces matérielles en attente. Sur une carte Nvidia de 4 Go, c'est la mémoire qui fixe le nombre de spectateurs.

**P-7. Un seul test de démarrage (P3).** Un mode `-selftest` qui essaie en un seul processus encodeurs, hwaccels, filtres, `vaapi_out` et `frame_queue_size`, et sort un JSON. Il remplacerait plusieurs dizaines de lancements (`hardware.go`, `vaapi.go`, `nvidia.go`). La TV en direct reprendrait ce résultat au lieu de refaire ses propres essais (`DetectEncoder`).

### A. Analyse de la bibliothèque (le serveur, avec FFmpeg)

- **A-1 (P1)** : **une seule passe ffprobe par fichier**, au lieu de 1 + N + M (flux principal, première image, extradata pour le WPP). `-show_streams -show_data` et `-read_intervals %+#1` se combinent dans le même appel.
- **A-2 (P1)** : **tous les sous-titres texte en une passe**, avec plusieurs sorties. Aujourd'hui, un film à 6 pistes est lu 6 fois en entier (`subtitles.go:23-55`).
- **A-3 (P2)** : **les aperçus mappent les tons avant la réduction**, avec la chaîne lente zscale + Hable en 4K, y compris pour le HLG et le DV5, dont les couleurs sortent fausses (`previews.go:47`). Réduire d'abord, puis `tonemap_protoflix` (`trc=hlg`, `trc=dovi`). C'est un changement côté serveur seulement.
- **A-4 (P2)** : **la copie hors ligne** (`convert.go`) a été laissée de côté par les étapes D et G :
  - débit moyen au lieu d'un CRF plafonné (jusqu'à +7 VMAF sur les pires 5 %) ;
  - tons avant la réduction, avec la chaîne lente ;
  - `bwdif` sur toutes les images, sans `deint=interlaced` ;
  - aucun matériel ;
  - aucun traitement du DV ni du HLG.

  À aligner sur la lecture.
- **A-5 (P3)** : **une passe de fond fusionnée** : planches d'aperçus, empreintes Chromaprint du début et de la fin, sous-titres pour les résumés, et plus tard détection des noirs et des silences pour les génériques. Un seul démultiplexage par épisode au lieu de quatre.

### H. Matériel et pilotes

- **H-1 (P2)** : **désentrelacement et incrustation sur la carte**. `bwdif_cuda`, `overlay_cuda`, `overlay_vaapi` et `bwdif_vulkan` existent en amont et manquent à `components.sh`. Aujourd'hui, un film entrelacé est refusé au décodage Nvidia, et un sous-titre incrusté fait sortir l'image de la carte.
- **H-2 (P2)** : **embarquer Mesa** (radeonsi pour VA-API, RADV et ANV), comme le fait jellyfin-ffmpeg. Les AMD et Intel d'une distribution ancienne ne dépendraient plus de son Mesa. Même logique qu'iHD aujourd'hui (ADR 0054). À décider : c'est un gros paquet de plus.
- **H-3 (P3)** : **i965** (le pilote `intel-vaapi-driver`) pour les Intel d'avant Broadwell, qui n'ont que lui.
- **H-4 (P3)** : **TV en direct** : `-g 50` fixe suppose 25 i/s. Utiliser `-force_key_frames` sur le temps, comme en VOD.

### BUILD. Construction

- **BUILD-1 (P1)** : **le vectoriseur sur amd64**. FFmpeg 9.1, construit avec GCC 12, ajoute `-fno-tree-vectorize` partout. Le correctif d'une ligne est prêt et donne un résultat identique au bit près (FATE et checkasm), mais sa vitesse n'a jamais été mesurée sur amd64 (README.md:4039). Deux voies :
  - mesurer amd64 avec GCC 12 et le correctif. Le patch 0029 de jellyfin-ffmpeg fait de même, en protégeant huffyuv et le CABAC x86 ;
  - ou construire FFmpeg avec **clang ≥ 17** (libstdc++ du système, donc rien ne change pour Debian 12). Clang vectorise par défaut et gère souvent mieux nos vecteurs GCC (`__builtin_shufflevector`).

  Un GCC plus récent imposerait une libstdc++ plus récente, à cause de chromaprint (C++). Option écartée.
- **BUILD-2 (P2)** : **PGO** sur le décodeur HEVC (CABAC, `hls_*` : du C chaud) et sur l'encodeur AAC. Gain typique de 3 à 8 % sur le C. Il faut un entraînement par architecture et rester reproductible. **LTO** : 0 à 3 %, à mesurer avec la PGO.
- **BUILD-3 (P3)** : **glibc-hwcaps**, avec `libavcodec` en versions `x86-64-v2` et `v3` à côté de la base, que le chargeur choisit seul. Seulement si BUILD-1 et BUILD-2 montrent que le C pèse encore. Pas de `-march` global : nous servons des processeurs sans AVX.
- **BUILD-4 (P1)** : D2, des correctifs appliqués sans tolérance.

### AMONT. Suivre FFmpeg

- **AMONT-1 (P1)** : **à reprendre de master dans notre 9.1**, en plus de DEC-2 :
  - `738961c65` : avec un `-ss` de sortie, les premiers segments HLS pouvaient sortir **sans audio** quand l'audio est copié ;
  - `8814ef441` : en fMP4, des fragments écrits avant la première frontière tombaient dans l'init ;
  - `201bb8737` : `-color_primaries` et `-color_trc` explicites n'étaient plus écrasés par l'image, ce qui sert à forcer le BT.709 après les tons.

  Chacun est à vérifier contre notre usage, puis passé par la porte de la section 1.
- **AMONT-2 (P2)** : **regrouper les correctifs AAC** 0021 à 0035 (15 correctifs empilés sur un codeur `nmr` tout neuf, qui va bouger) en 3 ou 4 correctifs cohérents, tenus dans une branche git rebasée avec `rerere`.
- **AMONT-3 (P2)** : **proposer à FFmpeg** ce qui est petit et exact : 0060-0063, 0019, 0040, 0027, 0080, 0002 (en option), 0020 (en nouveau drapeau) et les correctifs v4l2m2m génériques (0004, 0005, 0007-0009). FFmpeg refuse les intrinsèques : 0021, 0031, 0034, 0035, 0050 et la SIMD de 0070 devraient passer en NASM ou en `.S` pour être acceptés. Chaque correctif accepté est un correctif de moins à porter.
- **AMONT-4 (P3)** : **le nouveau swscale** (`-sws_flags unstable` en 9.1) en A/B sur la chaîne 4K 10 bits → 1080p 8 bits : vitesse et écart à spline36. Pas avant 9.2 en production.
- **AMONT-5 (P3)** : **libplacebo 7.387** (DV profil 7 FEL, réduction en lumière linéaire pour le HDR) comme référence du banc, pas dans le FFmpeg livré.
- **AMONT-6 (continu)** : **9.1.x** (plafonds de tuiles HEVC pour les cartes, débordements dans `dovi_rpuenc`, tranches d'une autre image rejetées) et la base **9.2**, qui succède à 9.1, pas une 10.

### M. Les mesures qui manquent

Sans elles, plusieurs décisions de ce plan restent des paris.
- **Machines** :
  - Ryzen 7840HS et sa Radeon 780M, en VA-API et en Vulkan ;
  - Ryzen 9 9000 X3D (Zen 5, AVX-512 : lectures groupées, VNNI) ;
  - un Intel de 12e génération ou après ;
  - une Intel Arc ou une RTX 40 (AV1).
- **Nvidia** :
  - HEVC `p3`/`p4` ;
  - réglages du HDR10 gardé ;
  - VMAF de la RTX face à Jellyfin ;
  - le deuxième spectateur hybride : est-ce la mémoire ou la limite de sessions ?
- **Pixel** : durcissement mesuré, AAC dans une construction de production, et 0050 présent dans le paquet livré.
- **Autres** : disques mécaniques ; 20 à 25 ms non expliqués au premier segment sur les cartes.

---

## 5. Ordre proposé

### Lot 1 : sûr, rapide, déjà prouvé ailleurs
Les défauts D1 à D9 et D11, puis :
- BUILD-4 (correctifs sans tolérance) ;
- AMONT-1 et DEC-2 (reprises de master) ;
- SON-1 (AAC à 48 kHz) ;
- A-1 et A-2 (une passe ffprobe, sous-titres en une passe) ;
- CAMBI et la référence 4:4:4 au banc (section 1).

Sans ce lot, rien dans la qualité ne se juge.

### Lot 2 : la qualité d'image, le plus gros gain visible
- Q-1 (tramage), Q-2 (chrominance), Q-3 (gamme), Q-4 (courbe en table, BT.2390 et spline en aveugle) ;
- puis Q-5, Q-6 et Q-7 ;
- puis Q-8 et Q-9 sur les cartes.

Chaque étape est jugée au CAMBI, au ΔE ITP et à l'image.

### Lot 3 : vitesse sans perte
- D3 et F-4 (CUDA) ;
- DEC-1 (`skip_loop_filter noref`) ;
- DEC-5 (mémoire des cartes, donc plus de spectateurs) ;
- BUILD-1 (vectoriseur ou clang sur amd64) ;
- DEC-3 ;
- F-2 (0070 : NEON, VNNI, anneau) ;
- SON-2 et SON-3.

### Lot 4 : FFmpeg piloté au lieu d'être relancé
- P-1 et P-2 (petits, gros effet sur les sauts) ;
- puis la mesure du coût réel d'un redémarrage ;
- puis P-3, P-4 et P-5 si cette mesure le justifie.

### Lot 5 : nouvelles sorties et matériel
- E-1 (en-têtes NVENC récents avec repli) ;
- Q-10 (HEVC Main 10 SDR) ;
- E-2 (AV1, dès qu'une machine le permet) ;
- H-1 ;
- A-3 et A-4.

### Lot 6 : en continu
- AMONT-2, AMONT-3 et AMONT-6 ;
- BUILD-2 et BUILD-3 ;
- DEC-4 (ARM) ;
- les mesures de M.

| Lot | Gain attendu | Coût | Risque pour l'image |
|---|---|---|---|
| 1 | défauts fermés, banc complet | faible | nul (corrections) |
| 2 | moins de bandes, couleurs et bords justes, tons moyens plus clairs | moyen | à juger : c'est le but du lot |
| 3 | quelques % de processeur ; des spectateurs de plus sur les cartes | moyen | nul (au bit près, ou contrôlé) |
| 4 | des sauts et des bascules en centaines de ms au lieu de secondes | élevé | nul |
| 5 | moins de débit au même VMAF (HEVC 10 bits, AV1), HDR mieux servi | moyen | à juger |
| 6 | entretien, portée | continu | nul |

Comme pour `PLAN.md`, chaque étape écrit ses mesures dans `README.md`, gain ou échec. Elle n'entre dans une version qu'avec ses contrôles faits.

---

## 6. Avancement

**Lot 1, 2026-12-01.** Les mesures sont dans `README.md` (« V2, lot 1 »).
- **Faits :** D1, D2 (il a trouvé 0010, qui ne s'appliquait plus que grâce à la tolérance), D4, D5, D7, D9, D11, A-1, A-2 ; reprise de `e689cc63f` en `0045` (−2 % sur le décodage HEVC, au bit près) ; au banc, CAMBI (`bench/cambi.sh`) et la référence 4:4:4 (`bench/tons-ref.sh`), avec leur point de départ chiffré.
- **Pas un défaut :** D6. Le découpage ne coupe que sur une image clé, et 0020 donne les mêmes segments.
- **Finis ensuite, le même jour :**
  - D3 sur la RTX : la même sortie, la même durée, un peu moins de processeur à plusieurs conversions.
  - D8 sous ASan et UBSan sur le Pixel : aucune erreur, les mêmes images que x86.
  - D12 : le nettoyage.
  - **D13**, trouvé en route : avec un clang récent, la mesure CUDA s'effondrait, 200 fois plus lente. Corrigé.
  - Le lot au bit près sur le N100 (AVX2). 0045 n'y gagne rien de mesurable.
- **Reprises écartées :** `738961c65`, `8814ef441` et `201bb8737` ne touchent pas notre usage (raisons dans le README). `4d218e16d` et `d20993326` passent au lot 3.
- **Construction officielle faite le 2026-12-01 au matin** (Debian 12, GCC 12, amd64 et arm64, toute la série V2) : au bit près sur le portable et le Pixel. Rien n'est publié.

**Lot 2, 2026-12-01, en cours.** Les mesures sont dans `README.md` (« V2, lot 2 »).
- **Q-2, la chrominance (`chroma=1`) : gagnante, et activée par défaut dans le filtre processeur.** +10,9 dB en luma sur une mire à bords colorés ; égal ou meilleur sur les films, sur les trois plans ; ΔE ITP un peu meilleur. Elle coûte +1,8 à +8 % du filtre (moins de 0,3 % de la chaîne sur un Ryzen). À porter en CUDA et en Vulkan.
- **Q-1, le tramage (`dither=1`) : il retire les bandes avant l'encodeur, mais x264 (`veryfast`, CRF 15) le défait.** L'option reste, éteinte : pour les encodeurs des cartes, à mesurer.
- **Q-11, l'AQ d'x264 à débit égal :** moins de bandes, mais 0,07 à 0,45 point de VMAF en moins. Candidat : `aq-mode=3:aq-strength=1.3`. À choisir à l'œil, après une mesure sur les 6 scènes.
- **Q-3, désaturer au lieu d'écrêter : pire en ΔE ITP partout où des couleurs sortent de la gamme, retiré.** Reste le mappage perceptif, à juger face à libplacebo.
- **Suite :** Q-4, la courbe en table, puis BT.2390 et spline à l'œil ; images côte à côte pour Q-11 et Q-4.

**Décisions du propriétaire, transmises le 2026-12-01 par « Architecture création » :**
- **Compilateur : pas de changement pour l'instant.** D'abord, mesurer sur amd64 le correctif qui garde le vectoriseur de GCC 12 : au bit près, puis la chaîne du serveur sur Forrest, Interstellar et Heart. On ne change que si le gain atteint au moins 3 % (BUILD-1).
- **Mesa : pas embarqué pour l'instant.** D'abord, une Radeon sous Debian 12 avec son Mesa d'origine, pour les tons Vulkan et VA-API. Si ça casse, on embarque Mesa, au moins dans l'image Docker ; sinon, un contrôle de version minimale avec repli sur le processeur suffit (H-2).
- **Courbe de tons : à l'œil, sur la TV, à l'aveugle** (Q-4). **Jugé le 2026-12-01 au matin : différences minimes. Hable reste le défaut et l'AQ actuelle est gardée** (Q-11 clos) ; BT.2390 reste une option du filtre processeur, sans portage sur les cartes.
- **Ordre suggéré :** `chroma=1` par défaut, puis un FFmpeg qui dure d'un saut à l'autre (P-4), puis les bandes à débit égal, puis NVENC récent, les sorties Main 10 et AV1, et les aperçus.

**Nuit du 2026-12-01, décodeur logiciel** (mesures dans `README.md`) :
- **0042, tables par bloc sans `memset`** : −0,3 à −1,3 % de processeur au décodage HEVC sur le portable, le N100 et Zetta, −1,8 à −2,1 % sur le Pixel, au bit près. Le numéro 0042, réservé au filtre de blocs 10 bits en AVX2 (DEC-3), est pris : celui-ci prendra le prochain libre.
- **BUILD-2, PGO et LTO : non retenues.** PGO −2 à −3 % sur le décodage 8 bits et H.264, rien en 10 bits ; LTO +3 % (plus lente). Sous le seuil de 3 % fixé par le propriétaire.
- **F-2, rapport 1/3** : sur Zetta, `zscale` (zimg) coûte autant vers 720p que vers 1080p, environ 10 % du décodage. Un chemin 1/3 rendrait de l'ordre de 1 % de la chaîne : laissé derrière les autres.


**Du 2026-12-02 au 2026-12-11** (mesures dans `README.md`, sections du même nom). La liste de travail transmise par « Architecture création » :
1. **Les bandes de couleur : fait.**
2. **Le Dolby Vision 5 en CUDA : fait.**
3. **La réserve de FFmpeg** (une carte ouverte d'avance, `0102`) : **fusionnée** (09bee0e9).
4. **« Jamais de pause » : fusionné** (4626c4d2).
   - La conversion change de taille en cours de route sans relance, HDR compris (`0090`, `0091`, `0103`).
   - Sur le N100, 2,9 à 3,1 s d'attente contre 4,3 à 5,4 s pour une relance.
   - Lue par hls.js 1.7.4 avec le son : mêmes PTS que le témoin, un trou de 77 ms sauté en 0,1 s.
   - **Reste :** ExoPlayer (TV ou téléphone), la mesure sur le portable, un film entier.
5. **DEC-5, la mémoire Vulkan : fait, fusionné** (12696368).
   - `0105` crée le DPB à couches à la taille du flux.
   - Sur Radeon, 25 à 38 % de mémoire en moins, avec les mêmes images au bit près sur cinq films entiers.
   - Nvidia n'est pas touché.
   - Écartés, trop faibles : `-frame_queue_size 1`, `-extra_hw_frames 0`, `-async_depth 1`.
6. **A-3 et A-4, les aperçus et la copie hors ligne par les tons de la lecture : faits, fusionnés** (d9fa85c8).
   - Les aperçus vont 2 fois plus vite pour 4 fois moins de processeur. Le HLG et le DV5 y sont compris.
   - La copie HDR va 2,2 à 3,7 fois plus vite.
   - **Décisions du propriétaire :**
     - `previewVersion` reste `v1`, et les aperçus faits restent. Les DV5, jamais faits, le seront au prochain passage.
     - Le plafond de la copie est le débit de la qualité, et le poids annoncé est un plafond. Une image n'est copiée telle quelle que sous ce débit (9639f1bb).
7. **L'écart avec Jellyfin : à faire.**
8. **Les sous-titres PGS sur Radeon : à faire.**
9. **Des films entiers : à faire.**
10. **La basse priorité : à faire.**
