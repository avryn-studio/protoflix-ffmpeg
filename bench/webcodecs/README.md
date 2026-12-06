# Labo WebCodecs + WebGPU

Prototype du 2026-11-27 : décoder les films dans le navigateur (WebCodecs) et y faire nos tons (WebGPU), sans conversion par le serveur. Résultats dans `engine/ffmpeg/README.md`, section « Lire dans le navigateur ».

- `serve.mjs` : sert ce dossier sur `127.0.0.1:8765`, et enregistre ce que la page envoie en `PUT /out/<nom>`.
- `mp4.js` : lecteur fMP4 minimal (configuration HEVC et échantillons de la piste vidéo), sans dépendance.
- `lab.html`, `lab.js` : le banc de décodage (`window.__lab.bench(fichier, 'prefer-hardware')`).
- `probe.js` et `model.js` : ce que WebGPU voit d'une image 10 bits, face aux codes exacts décodés par FFmpeg.
- `compare.js` : l'image de Chrome face à celle de `tonemap_protoflix`, sur la même image.

**Les extraits** se placent dans `media/` et ne sont pas suivis par git. Ce sont des fMP4 de 20 s, copiés sans réencodage :

```
ffmpeg -ss 20 -t 20 -i film.mkv -map 0:v:0 -c copy -tag:v hvc1 -movflags +frag_keyframe+empty_moov+default_base_moof -f mp4 media/nom.mp4
```

Ajouter, pour les comparaisons :
- la première image en `yuv420p10le` (`media/nom.yuv`) ;
- l'image de notre filtre en PNG (`media/nom-pf.png`).
