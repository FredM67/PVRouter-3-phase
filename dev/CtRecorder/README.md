# Enregistreur de TC (CT recorder)

[![Français](https://img.shields.io/badge/🇫🇷%20Langue-Français-blue?style=for-the-badge)](README.md) [![English](https://img.shields.io/badge/🌍%20Language-English-red?style=for-the-badge)](README.en.md)

---

Un croquis autonome qui enregistre la chaîne ADC du routeur (une tension et un courant, sans calibration), et un outil Python (`analysis/ct_recorder/`) qui cherche le filtre du TC (`lpf_gain` et `alpha` dans `calibration.h`) pour votre carte. Il peut aussi conclure qu'aucun filtre n'est nécessaire.

> **Pas encore testé sur une vraie carte.** Le croquis et l'outil sont vérifiés par les tests natifs, par le simulateur et par des enregistrements synthétiques, pas sur un routeur réel.

## Câblage

- Seule la charge de la paire enregistrée est branchée et pilotée. Les autres charges sont éteintes.
- La charge est pilotée par la broche 5 (la première charge des deux configurations livrées), à travers la sortie triac ou SSR à passage par zéro du routeur, pas un relais. Les broches 6 et 7 restent à l'état OFF. Pour une autre broche, ajoutez `-D CTR_LOAD_PIN=<broche>` à l'environnement dans `platformio.ini` (D2 à D13, ni D6 ni D7).
- Une charge résistive (chauffe-eau) sert de référence.
- La paire enregistrée est V1/I1. L'enregistreur du routeur monophasé, avec des environnements pour CT1 et CT2, est dans [PVRouter-1-phase](https://github.com/FredM67/PVRouter-1-phase/tree/dev/dev/CtRecorder).
- Le TC enregistré ne doit voir que le courant de la charge. I1 est un TC du réseau : il voit toute la maison et l'export du PV. Placez le TC autour du seul câble d'alimentation du chauffe-eau. Sinon, enregistrez avec tout le reste éteint et sans PV (la nuit, par exemple).

## Choisir l'environnement

Un environnement par type de carte (dossier `dev/CtRecorder`) :

| Environnement | Routeur | Carte | Écart entre échantillons |
|---|---|---|---|
| `three_phase_old` | triphasé | ancienne | 624 µs |
| `three_phase_new` | triphasé | nouvelle | 624 µs |

Il faut un jeu de valeurs par type de TC et par écart entre échantillons.

## Marche à suivre

Depuis la racine du dépôt. Installation de l'outil (une fois) :

```bash
pip install -r analysis/ct_recorder/requirements.txt
```

1. **Téléverser le croquis** (remplacez l'environnement) :

   ```bash
   cd dev/CtRecorder
   pio run -e three_phase_old -t upload
   cd ../..
   ```

   Le croquis est téléversé une fois. Chaque capture lui parle ensuite par le port série : le script de capture envoie le filtre (`--filter`) et le motif d'impulsions (`--pattern`) sous forme de commandes, puis la commande d'enregistrement, et sauve ce que le croquis renvoie. Rien n'est téléversé à nouveau entre deux captures. Sans `--pattern`, le croquis utilise son motif par défaut : 5, 10, 25 et 50 cycles secteur en marche, chacun suivi de 150 à l'arrêt. Un motif envoyé reste en place jusqu'à la réinitialisation de la carte.

2. **Enregistrer sans filtre**, au moins 3 minutes (180 s) avec le motif d'impulsions par défaut :

   ```bash
   cd analysis
   python -m ct_recorder.capture COM3 --seconds 180 -o sans_filtre.ctr
   ```

   `COM3` est le port série (500 000 bauds). Ouvrir le port peut réinitialiser la carte. Le croquis refuse alors d'enregistrer pendant 120 s, et la capture attend. Comptez donc environ 2 minutes de plus par capture. Avec `--no-wait`, la capture s'arrête avec une erreur au lieu d'attendre. Le motif se change avec `--pattern ON,OFF[,ON,OFF...]` (en cycles secteur, 8 paires au plus).

3. **Analyser** :

   ```bash
   python -m ct_recorder.analyse sans_filtre.ctr --plots graphiques
   ```

   Le rapport donne le filtre trouvé et le verdict. Avec `--plots`, `switch_on.png` et `switch_off.png` montrent le courant brut, filtré et la référence pour la plus longue impulsion.

4. **Vérifier avec le filtre** (valeurs données par le verdict), puis comparer :

   ```bash
   python -m ct_recorder.capture COM3 --seconds 180 --filter 0.004626 9.344 -o avec_filtre.ctr
   python -m ct_recorder.analyse sans_filtre.ctr --compare avec_filtre.ctr
   ```

   `0.004626` et `9.344` sont des valeurs d'exemple, tirées d'un enregistrement synthétique. Utilisez celles qu'affiche votre analyse. `--filter ALPHA GAIN` est accepté pour alpha de 0,00005 à moins de 0,0625 et un gain de 0 à moins de 64. Un gain de 0 coupe le filtre (c'est l'état à la mise sous tension).

## Règles à respecter

- Le croquis refuse d'enregistrer (`#ERR warming up`) pendant les 120 premières secondes après la mise sous tension ou une réinitialisation. L'ouverture du port série peut réinitialiser la carte (selon la carte et le pilote). Le filtre de décalage continu du firmware se stabilise avec une constante de temps d'environ 20 s. La capture attend et réessaie, sauf avec `--no-wait`.
- Enregistrez au moins 3 minutes avec le motif par défaut (au moins 10 impulsions environ). Avec moins, l'estimation de la constante de temps du TC n'est pas fiable.
- Les commandes ne sont pas lues pendant un enregistrement (tampon d'entrée série de 64 octets).

## Lire le résultat

L'analyse mesure l'erreur d'énergie sur les cycles ON de chaque impulsion. Pour un TC linéaire, la queue à la coupure reflète l'affaissement à l'enclenchement : sur une impulsion et sa queue, l'erreur s'annule (colonne « with tail », proche de 0). Le compteur d'énergie du routeur intègre tous les cycles, donc l'affaissement du TC ne fausse pas l'énergie à long terme. Le filtre remet l'énergie dans les bons cycles, ce qui compte pour les décisions du routeur cycle par cycle.

- **« no filter needed »** : l'amélioration est dans la dispersion d'une impulsion à l'autre. Laissez `lpf_gain` à 0.
- **« filter needed »** : le verdict imprime les deux lignes à coller dans `Mk2_3phase_RFdatalog_temp/calibration.h` :

  ```cpp
  inline constexpr float lpf_gain{ 9.344 }; /**< setting this to 0 disables this extra processing */
  inline constexpr float alpha{ 0.004626 };
  ```

  Ces valeurs sont des exemples, tirés d'un enregistrement synthétique. Utilisez celles qu'affiche votre analyse.

- Le décalage V/I ajusté est limité de −0,5 ms à +2 ms (36° à 50 Hz). Positif, le courant est en avance : c'est le cas normal (ordre des conversions et avance du TC). Un avertissement signale la limite haute. Un courant en retard de plus de 0,5 ms est refusé (charge sur une autre phase, ou mauvaise paire).
- Si le courant n'est pas proportionnel à la tension (charge non résistive, ou TC sur une autre phase), l'analyse refuse et ne donne pas de filtre.
- Une note indique quand la fin de la queue du TC ne peut pas être confirmée avec 10 bits (queue trop courte devant la résolution).
- Les impulsions des 10 premières secondes, avec un dépassement du tampon, ou sans courant (thermostat du chauffe-eau coupé), sont écartées et listées. S'il reste moins de 4 impulsions, l'analyse refuse.

## CT court-circuité : la fuite de V dans I

Avec l'entrée d'un CT court-circuitée, le datalog devrait afficher 0 W ; un watt environ signifie qu'un peu de la tension atteint l'entrée de courant. `ct_recorder.leak` la mesure sur un enregistrement fait avec l'entrée du CT court-circuitée :

```bash
cd analysis
python -m ct_recorder.leak shorted.ctr --powercal 0.14794
```

Il affiche la puissance que le firmware calcule à partir des échantillons (au signe de l'ISR : le datalog affiche l'opposé), le taux de fuite de V dans I et les codes de courant vus, sur tous les cycles puis selon l'état de la charge. L'enregistreur enregistre V1/I1 ; une autre phase demande d'autres indices dans `chain_layout.h` (non commités). Un cas traité, avec les trois phases d'une carte récente (en anglais) : [`analysis/shorted_ct_leak/`](../../analysis/shorted_ct_leak/README.md).

## Fichiers

- `main.cpp` : le croquis (commandes `F` filtre, `B` motif, `R` durée, lignes d'en-tête, `#BEGIN`/`#END`).
- `sample_path.h`, `chain_layout.h`, `burst_pattern.h`, `frame.h`, `ring_buffer.h` : la chaîne d'échantillons comme le firmware, la disposition des voies, le motif, le format des trames, le tampon.
- `test/` : tests natifs (`pio test -e native`).
- Le firmware n'est pas modifié : le croquis inclut `ct_filter.h` et `load_map.h` de `Mk2_3phase_RFdatalog_temp/`.

## Partagé avec PVRouter-1-phase

Les mêmes fichiers sont dans [PVRouter-1-phase](https://github.com/FredM67/PVRouter-1-phase) : `main.cpp`, `burst_pattern.h`, `chain_layout.h`, `frame.h`, `ring_buffer.h`, `sample_path.h`, `test/` et `analysis/ct_recorder/`. Seuls `platformio.ini` et les README diffèrent. Une modification de l'un de ces fichiers va dans les deux dépôts. L'analyse lit le routeur, la carte et le TC enregistré dans l'en-tête de l'enregistrement, et donne les réglages de ce firmware : ici `lpf_gain` et `alpha`.
