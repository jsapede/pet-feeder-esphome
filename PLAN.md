# Plan d'action — passage à un distributeur ESP souverain

Objectif : supprimer la dépendance au planning du MCU et au parsing de sa trame,
faire porter à l'ESP le quota 24 h glissantes et l'anti-glouton, et laisser HA
envoyer de simples demandes de distribution.

Contrainte : le feeder fonctionne. Aucune bascule avant que chaque phase n'ait
son critère de sortie vérifié.

---

## Phase 0 — Cadrage (fait)

- Sources amont clonées et lues : `vendor/esphome-miot`, `vendor/dispenser-schedule-card`.
- Cause du `strtok` identifiée dans la config amont (voir `docs/protocole-miot.md`).
- Contrat HA de la carte relevé dans son code (`docs/contrat-ha.md`) : il est
  conservable, donc **la carte n'a pas à être réécrite** dans un premier temps.
- Firmware v2 écrit, hors production, nom d'appareil `feeder-dev`.
- Critère de sortie : `esphome config` valide + `esphome compile` réussit +
  `tools/test_core.cpp` passe.

## Phase 1 — Recette hors matériel

Ce qui se vérifie sans l'appareil :

- `tools/test_core.cpp` : plan, seau, verdict, fenêtre de rattrapage.
- `esphome compile` : le firmware produit un `firmware.bin`.
- Rejeu des cas limites de la boucle de décision avec les mêmes règles que
  `interval:` (une simulation Python si le doute persiste).

Ce qui ne se vérifie pas sans matériel, et qu'il ne faut donc pas prétendre
acquis : comportement du MCU quand on lui retire son planning, latence réelle
du `feedsuccess`, format exact de `5/12` (devenu inutile).

Durée estimée : déjà fait, ~30 min.

## Phase 2 — Premier flash, en observation

Objectif : voir le firmware vivre sans changer la logique de la maison.

- Flasher `feeder-dev.yaml` en **changeant le nom** ? Non : un seul appareil
  physique. Deux options, à trancher avant de flasher :
  - **A (recommandée)** : flasher v2 avec `name: feeder` (donc la config de prod),
    et neutraliser côté HA les automatisations qui distribueraient pendant
    l'observation (caméra + limitation). Retour arrière = reflasher l'ancien firmware
    sauvegardé, ~5 min.
  - **B** : flasher avec `name: feeder-dev` pour un appareil HA séparé, observer
    en parallèle ; mais l'ancien firmware ne tourne plus, donc la maison perd le
    planning pendant l'observation, et les `entity_id` changent.
- Pendant 48 h : relevé de `portions_24h`, `quota_restant`, `last_verdict`,
  `raw_feed_plan`, et comparaison avec les distributions réelles constatées par
  l'historique `dispensed_today`.
- Critère de sortie : 3 jours sans créneau manqué, quota cohérent avec les
  portions réellement distribuées, aucun redémarrage inattendu.

Durée : 48-72 h d'observation, 30 min de mise en place.

## Phase 3 — Bascule du quota et de l'anti-glouton

- HA n'appelle plus `dispense_food` sur détection caméra mais `request_feed`.
- Suppression de `timer.minuteur_distribution_camera` et de
  `automation.anti_glouton`.
- Suppression de `automation.limitation_distributeur`,
  `binary_sensor.limite_distributeur_croquettes`,
  `automation.reset_planning_distributeur`.
- Critère de sortie : une demande caméra refuse bien quand le quota est épuisé
  (preuve : `last_verdict` = `quota`), et accepte sinon.

Durée : ~1 h, réversible (les automatisations sont sauvegardées avant suppression).

## Phase 4 — Ménage de la carte et du dashboard

- Vérifier la configuration réelle de la carte (quel `switch`, `toggle` utilisé).
- Basculer la carte sur `switch.feeder_feeding_schedule` (désormais visible).
- Retirer du dashboard toute référence à `select.pet_feeder_schedule_engine`.
- Critère de sortie : la carte ajoute/modifie/supprime un créneau et le plan
  persiste après un redémarrage de l'ESP.

Durée : ~45 min.

## Phase 5 — Nettoyage

- Archiver l'ancien firmware et le firmware v2 devient la référence unique.
- Mettre à jour la skill `esphome-devices` et `distributeur-croquettes-reprogrammation`
  avec le contrat v2 et la recette de compilation hors dashboard.

---

## Décisions prises, et pourquoi

| Décision | Raison | Alternative écartée |
|---|---|---|
| Plan en NVS sous forme de chaîne, format de la carte | une seule vérité, aucun parsing de trame, la carte lit directement | tableau de structs persisté : plus de code, même résultat |
| Seau à jetons (25/24 h) plutôt que compteur calendaire | interdit les 50 portions à cheval sur minuit, sans horodatage à stocker | anneau des 24 dernières distributions : exact mais inutilement lourd pour décider |
| Débit du seau **au `feedsuccess`**, réservation au tir | une distribution échouée ne consomme pas de quota, un double tir reste bloqué | débiter à la demande : consommation fantôme sur échec |
| Heure HA + SNTP | distribue même HA éteint | HA seul : c'est le défaut actuel |
| `5/5 = 0` à chaque boot, planning MCU jamais réécrit | le MCU ne peut pas distribuer en doublon | vider le planning MCU : non testé sur ce modèle |
| Fenêtre de rattrapage de 10 min | un reboot à 8:47 ne perd pas le créneau de 8:45 | tolérance ±1 min actuelle : perd le créneau sur un simple reboot |

## Risques identifiés
- **Double distribution au premier flash** si l'ancien firmware a déjà distribué
  le créneau du jour et que le nouveau ne connaît pas cet état (le plan NVS
  démarre neuf). Mitigation : flasher hors fenêtre de créneau, ou immédiatement
  après un créneau.
- **Perte du plan** si la NVS est effacée (flash complet, `restore` du MCU). Le
  plan par défaut est réappliqué ; à documenter pour ne pas croire à une panne.
- **`number.quota_portions` restauré** : changer la valeur par défaut dans le
  YAML ne suffit pas après le premier flash, il faut pousser la valeur depuis HA
  (piège déjà connu sur ce type d'entité).
- **Le MCU peut encore distribuer** s'il a un planning actif et que le flag
  `5/5` n'est pas respecté après une coupure : à surveiller sur les premières
  48 h (aucune distribution inattendue dans `feedsuccess` avec `4/5` à 255).

## Corrections amont autorisées (carte et libs)

Décision explicite : le code source de la carte `dispenser-schedule-card` et de
la lib `esphome-miot` **peut être corrigé** s'il y a un bug, une erreur ou une
limite qui gêne. Ce n'est plus une contrainte de ne pas y toucher.

Règle de méthode, pour que ce soit réversible et auditable :

- `vendor/` reste un clone amont **propre** (épinglé au commit cloné). Il n'est
  jamais édité en place.
- Toute modification upstream vit dans `patches/<depot>/<sujet>.patch`, produite
  par `git -C vendor/<depot> diff`, et s'applique par `git apply`.
- Le firmware ne dépend d'un fork que si un patch est réellement nécessaire ;
  aujourd'hui **aucun patch n'est requis** (le contrat de la carte est conservé,
  et le parsing de trame a été supprimé plutôt que réparé).

Cas où un patch deviendrait justifié :

1. La carte ne sait pas afficher le quota restant ni le verdict de refus, et on
   veut cette information dans l'interface du distributeur (extension, pas bug).
2. La lib `miot` devrait exposer un `event` de distribution avec la quantité
   dans le même message, pour supprimer la lecture séparée de `4/4`.
3. Un défaut réel de la carte apparaît à l'usage (par exemple un `switch`
   `internal` qui l'empêche de fonctionner, ou l'absence de `actions.toggle`
   dans la version installée).

Procédure de build d'une carte patchée, si on y vient : build rollup
(`npm ci && npm run build`), le bundle produit remplace la ressource HACS dans
`/opt/homeassistant/config/www/`, et le patch reste la source de vérité
versionnée ici.

