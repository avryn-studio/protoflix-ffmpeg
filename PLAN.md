# Plan : améliorer FFmpeg pour ProtoFlix, la qualité d'abord

Version du 2026-11-10. Elle remplace le plan du 2026-11-09, dont le bilan suit.

**But.** Une image et un son plus fidèles que Jellyfin et Emby, à débit égal ou moindre, sur les mêmes machines. Ensuite seulement, plus vite. Une amélioration de vitesse qui coûte de la qualité visible est refusée.

## Bilan du premier plan (2026-11-09)

| Étape | Résultat |
|---|---|
| Banc de mesure | Fait (`bench/bench.sh`) |
| 1. Décodage | `-skip_loop_filter noref` retenu : 1 à 3 % de gain, SSIM ≥ 0,9994 |
| 2. Réduction fusionnée | Abandonnée : aucun gain mesuré |
| 3. Filtre de tons | `tonemap_protoflix` fait : plus rapide que la table, au niveau de `tonemapx`. Restent l'AVX-512, le choix des lectures groupées, le HLG et le Dolby Vision |
| 4. iGPU | Correctif 0002 (tons sans métadonnées de mastering) fait. Défaut d'encodage de taille réglé par FFmpeg 8.1 et iHD 25 |
| 5. Compilation | Pas commencée |
| 6. Distribution | Faite : FFmpeg livré dans chaque version, construction unique sur Debian 12 (ADR 0041) |
| 7. Branchement | Fait : filtre détecté et utilisé au démarrage |

Avancement du plan du 2026-11-10 : A, D et E faits ; le filtre de tons devant `tonemapx` (G, en partie) ; B fait sur l'iGPU (VAAPI) le 2026-11-11, à faire sur Nvidia et à regarder sur la télé. C fait en SDR sur l'iGPU le même jour (HEVC au lieu de H.264) ; restent Nvidia et l'AV1. D et E terminés le même jour : taille de l'image sous une limite de débit (D), option « Voix renforcée » (E). F commencé le même jour : HLG dans `tonemap_protoflix`, puis le pic de chaque scène mesuré à la volée (proche de libplacebo), puis le Dolby Vision profil 5 remis en forme par son RPU (même décodage que libplacebo). F est terminé. H commencé le même jour : construction croisée arm64 avec les correctifs du Pixel (gs101), même sortie au bit près que le FFmpeg de Pixel Server sur un film 4K HDR10 ; le Pixel y est passé le soir même. Le 2026-11-12, version NEON du filtre de tons et tranches adaptées aux gros et petits cœurs : la chaîne du Pixel avec ce filtre passe de 18,9 à environ 12,5 s pour 30 s de film. G, démarrage et sauts, le même jour : les images non référencées écartées pendant le rattrapage d'un saut (correctif 0015), jusqu'à 0,9 s de moins avant le premier segment sur le Pixel. Puis dav1d et x264 construits par nous, lectures groupées en AVX-512 seulement, et `low_power` écarté (il faut HuC) : G est terminé. I commencé le 2026-11-13 : seulement les composants que ProtoFlix utilise (192 décodeurs au lieu de 524, 8 protocoles au lieu de 29, 21 bibliothèques jointes ramenées à 7), toute la bibliothèque du Pixel lue à l'identique. Le même jour : fuzzing sous AddressSanitizer du filtre de tons, des métadonnées Dolby Vision et du correctif 0015, sans aucune erreur ; veille des versions (`watch.sh`), qui signale FFmpeg 9. I est terminé. Le même soir, la base passe à FFmpeg 9.0.2 : correctifs reportés, un défaut des playlists HLS de type EVENT corrigé (0016), mêmes images et mêmes vitesses sur le Pixel. Le 2026-11-14, OpenSSL du système pour la TV en `https` (FFmpeg livré sous GPL version 3), puis Nvidia construit (nvenc, NVDEC, `scale_cuda`), à essayer sur une carte. Le même jour, la TV en direct passe sur la carte (VAAPI) et sur la puce du Pixel, bwdif remplace yadif, les décodeurs des applications passent à FFmpeg 9, et C est mesuré sur la puce du Pixel : son HEVC seulement quand le flux est tenu à 6 Mb/s ou moins. Mesures dans `README.md`.

## Règles de chaque étape

**Qualité, la règle qui décide.** Une étape se mesure face à ce que fait le serveur aujourd'hui, sur la même scène :
- **Vidéo, mesure perceptive :** VMAF (modèle 1080p) et SSIM, sur 6 scènes de 3 films au moins : sombre, claire, grain, mouvement, aplats, peau. Une étape qui change l'encodage doit **gagner en VMAF à débit égal, ou garder le même VMAF à débit moindre**. Une perte de plus de 0,5 point VMAF sur une seule scène, ou de plus de 0,002 en SSIM, la fait refuser.
- **Vidéo, à l'œil :** une image fixe par scène, côte à côte, regardée en entier à 100 %. Ce que VMAF ne voit pas, comme le banding des dégradés, les aplats sombres ou les couleurs de peau, décide aussi.
- **Tons HDR :** écart de couleur (ΔE ITP) face à la référence exacte (zscale en flottants), et regard humain sur les scènes sombres et les hautes lumières.
- **Audio :** ViSQOL (mode audio) face à l'original décodé, plus une écoute au casque des passages de dialogue et de musique.

**Les outils de mesure ne sont pas livrés.** Ils sont construits à part pour le banc (libvmaf, ViSQOL), jamais dans le FFmpeg des versions.

**Vitesse.** Chaîne complète, 3 passes alternées, au calme (`docker ps` vide, pas d'autre essai lourd), avec les fils que le serveur donne (`-threads` d'`encodeThreads`). Voir les pièges consignés dans `README.md`.

**Repli.** Une machine sans le jeu d'instructions, le pilote ou le client qu'il faut garde la chaîne d'avant, sans erreur.

**Machines.** Le serveur OVH (Xeon E-2386G, UHD 750), le poste de développement (Ryzen 7 5700G, Radeon intégrée, GTX 1080) et le Pixel 6 (ARM, puce vidéo Exynos). Plus tard, un Intel N100.

## Les étapes, par ordre d'intérêt

### A. Mesurer la qualité comme il faut (préalable à tout le reste)
- Banc VMAF : FFmpeg du banc avec libvmaf, modèle `vmaf_v0.6.1` en 1080p ; `bench.sh quality` mesure VMAF en plus de SSIM et PSNR.
- Images de comparaison côte à côte, produites par le banc.
- Mesure audio : ViSQOL, sur 4 extraits (dialogue en 5.1, musique, effets, silence et bruit de fond).
- **Point de départ chiffré**, consigné dans `README.md` : ProtoFlix actuel, Jellyfin et Emby, mêmes extraits, même débit.

### B. Garder le HDR quand l'écran le sait (le plus gros gain visible)
Aujourd'hui, un film HDR converti, par exemple pour réduire le débit ou passer de 4K à 1080p, perd toujours son HDR, même vers une télé HDR. Une télé HDR doit recevoir du HDR.
- Sortie **HEVC Main 10 en HDR10**, métadonnées de mastering et de niveau lumineux recopiées, pour les clients qui lisent le HEVC 10 bits en HDR : Android TV, mobile, Safari.
- Sur l'iGPU (`hevc_vaapi` en Main 10), puis sur Nvidia (`hevc_nvenc`). Sur le processeur, x265 est trop lent en direct : le HDR n'y est gardé que si le débit est tenu, sinon on mappe les tons comme aujourd'hui.
- Réduction 4K → 1080p en 10 bits, sans passer par 8 bits.
- Contrôle : couleurs et lumières identiques à la source réduite (ΔE ITP), métadonnées présentes et lues par la télé de référence (HYUNDAI, Android TV).

### C. HEVC, et plus tard AV1, en sortie SDR
- Pour les clients qui le lisent : HEVC (iGPU ou Nvidia), environ 40 % de débit en moins pour le même VMAF, ou une meilleure image au même débit. Cela compte surtout à distance, sur une connexion lente.
- AV1 seulement là où l'encodeur matériel existe (Intel Arc, Nvidia 40xx et suivantes), à mesurer.
- Le serveur choisit la sortie selon le client : profil HEVC annoncé, et encodeur matériel essayé au démarrage.

### D. Le réglage d'x264, sur le processeur
- **CRF plafonné** au lieu du débit moyen : `-crf N -maxrate D -bufsize 2D`. Une scène facile prend moins de débit, une difficile garde sa qualité jusqu'au plafond. À comparer en VMAF au débit moyen, à débit total égal.
- `aq-mode=3`, qui protège mieux les zones sombres et les dégradés du banding, et le réglage psychovisuel (`psy-rd`), comparés scène par scène.
- `subme`, `ref` et `me` revus à la lumière du VMAF plutôt que du seul SSIM : `subme=1` a été choisi au SSIM, à revérifier.
- Débit du 1080p à distance (4 Mb/s et moins) : chercher le meilleur VMAF.

### E. Le son
- **Codeur AAC :** `-aac_coder twoloop` (le codeur par défaut de FFmpeg, meilleur) au lieu de `fast`, si son coût reste faible face au reste de la conversion. À mesurer au ViSQOL et au temps.
- **Opus** pour les clients qui le lisent (Chrome, Firefox, Android) : meilleur que l'AAC à débit égal.
- **Réduction 5.1 → stéréo :** le mélange par défaut rend les dialogues trop bas, la plainte la plus courante sur Jellyfin. Un mélange avec la voix centrale mise en avant, sans écrêtage, choisi à l'écoute et au ViSQOL.
- Option « voix renforcée », réglée par l'utilisateur, plus tard.

### F. Tons HDR, la qualité de la courbe
- **Pic de chaque scène** mesuré à la volée (histogramme des images précédentes, lissé), au lieu du pic annoncé par le film ou d'une valeur supposée. Les scènes sombres gagnent en détail, les hautes lumières ne sont plus écrasées.
- **HLG** dans `tonemap_protoflix` : il passe aujourd'hui par la chaîne lente.
- **Dolby Vision profil 5** (couleurs fausses sans traitement) et **profil 8** : appliquer la remise en forme décrite par les données RPU, que le décodeur HEVC de FFmpeg exporte déjà.
- Contrôle : ΔE ITP face à la référence exacte, et regard sur les scènes sombres. Le profil 5 se compare à libplacebo, la référence.

### G. Plus vite, sans rien perdre
- Filtre de tons : version AVX-512, et lectures groupées choisies à l'exécution selon le processeur (lentes avec la protection contre Downfall).
- Bibliothèques de codecs construites par nous, aux dernières versions : dav1d (AV1, de plus en plus courant dans les fichiers), x264 et x265. Liées en statique, ce qui retire aussi des fichiers joints.
- iGPU : encodage basse consommation (`low_power`), à mesurer en nombre de flux simultanés.
- Démarrage et sauts : taille d'analyse de l'entrée et anticipation d'x264, sans perte au VMAF sur le premier segment.

### H. Une seule version, Pixel compris (arm64)
- Construction arm64 de notre FFmpeg (émulation la nuit sur le poste, ou machine arm64).
- Le Pixel a aujourd'hui son propre FFmpeg, celui de Pixel Server, pour le filtre `scale_g2d` de sa puce. Reprendre ce filtre comme correctif de notre FFmpeg : le Pixel aurait alors notre filtre de tons et nos correctifs, et une seule version à suivre.
- Version NEON du filtre de tons, mesurée sur le Pixel.

### I. Sécurité et taille
- **Composants réduits** à ce que ProtoFlix utilise : `--disable-everything`, puis la liste exacte des décodeurs, démultiplexeurs, filtres, protocoles et encodeurs utilisés. C'est moins de code face aux fichiers hostiles, et un binaire plus petit. Contrôle : toute la suite du moteur, et des fichiers réels de chaque format de la bibliothèque.
- **Fuzzing** de notre filtre et de nos correctifs : images et tailles hostiles.
- **Veille des versions** : un rappel quand FFmpeg ou une bibliothèque jointe publie une version corrective ou un avis de sécurité, pour tenir les 7 jours promis (ADR 0041).

## Ordre proposé

1. **A**, sans quoi rien ne se juge.
2. **E**, son AAC et stéréo : simple, et touche toutes les lectures converties.
3. **D**, x264 : toutes les conversions sur le processeur.
4. **B**, HDR gardé : le plus gros gain, mais le plus long, côté serveur et clients.
5. **C**, puis **F**, puis **G**, **H** et **I** en continu.

Chaque étape écrit ses mesures dans `README.md`, gain ou échec, et ne passe dans une version qu'avec ses contrôles faits.
