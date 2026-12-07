# Contrat HA : ce qui doit rester stable

Source : `vendor/dispenser-schedule-card/src/devices/XiaomiSmartFeeder.ts` et
`docs/xiaomi-smart-feeder.md` du dépôt amont, plus l'ancien firmware maison.

## La carte `dispenser-schedule-card`

Configuration actuelle du type `xiaomi-smart-feeder` :

```yaml
type: custom:dispenser-schedule-card
device:
  type: xiaomi-smart-feeder
  entity: sensor.feeder_raw_feed_plan
  switch: switch.feeder_feeding_schedule
  actions:
    add: esphome.feeder_add_scheduled_feed
    edit: esphome.feeder_edit_scheduled_feed
    remove: esphome.feeder_remove_scheduled_feed
    toggle: esphome.feeder_toggle_scheduled_feed   # optionnel
```

Ce qu'elle attend, précisément :

- **état** : `id,hour,minute,amount,status` concaténé, jusqu'à 10 entrées.
  Son regex (`XiaomiSmartFeeder.ts:24-25`) accepte n'importe quel séparateur
  entre enregistrements ; on conserve l'espace, comme aujourd'hui.
- **statuts** : `0` distribué, `1` échec, `2` remis au lendemain (créneau créé
  ou déplacé vers une heure déjà passée), `3` abandonné par l'anti-glouton,
  `254` en cours, `255` à venir.
- **amount** : 1 à 30.
- **switch** : bascule globale du planning (l'entrée reste, seule l'activation
  change).
- **actions** : arguments `id`, `hour`, `minute`, `amount` (`portions` accepté).

Tant que ce contrat est respecté, **aucune modification de la carte n'est
nécessaire**. Le firmware v2 l'expose à l'identique, et le nom d'appareil de
production reste `feeder`, donc les `entity_id` ne bougent pas.

## État réel constaté dans HA (audit du 2026-12-04)

- La carte n'est pas câblée comme la doc amont le suggère : ses deux exemplaires
  du dashboard `lovelace` (`views[0].sections[0].cards[9]` et
  `views[6].sections[0].cards[0]`) utilisent
  `switch: switch.pet_feeder_feeding_distribution`, c'est-à-dire
  **l'interrupteur général**, pas le planning. Aujourd'hui les deux sont donc
  confondus.
- `switch.feeder_feeding_schedule` est `internal: true` dans l'ancien firmware
  (nom « Feeding Schedule (hidden) ») : il n'a pas d'entité HA, la carte ne peut
  pas s'y brancher.
- `select.pet_feeder_schedule_engine` n'est référencé par **rien** (aucune
  automatisation, script, helper ou carte) : sa disparition est sans effet.
- `switch.pet_feeder_feeding_distribution` est référencé par
  `automation.limitation_distributeur`, `automation.reset_planning_distributeur`,
  les automatisations de présence globale et de mode vacances
  et les deux cartes : il doit rester l'interrupteur **général** (vacances,
  présence), ce que fait v2.
- `sensor.<dev>_total_journalier` alimente le helper `threshold` « limite
  distributeur croquettes » (upper 24.0), lui-même lu par
  `automation.alerte_distributeur_de_croquette_vide`. Le `utility_meter`
  « Portions quotidiennes » a été supprimé le 2026-12-05 : le capteur porte
  `state_class: total_increasing`, donc il joue lui-même le rôle de compteur
  de service public.
- Changer le `switch` de la carte vers `switch.feeder_feeding_schedule` est une
  modification de dashboard (deux blocs), pas de code.

## Entités et services exposés par v2

| entité / service | type | rôle |
|---|---|---|
| `sensor.<dev>_raw_feed_plan` | text_sensor | plan, format carte |
| `switch.<dev>_feeding_schedule` | switch | planning actif |
| `switch.<dev>_feeding_distribution` | switch | autorisation générale |
| `sensor.<dev>_total_journalier` | sensor `total_increasing` | total du jour, toutes origines |
| `sensor.<dev>_auto_total_journalier` | sensor | part du planning et de la caméra, jour |
| `sensor.<dev>_manuel_total_journalier` | sensor | part du bouton et du service, jour |
| `sensor.<dev>_total_24h` | sensor | fenêtre glissante, toutes origines |
| `sensor.<dev>_auto_total_24h` | sensor | fenêtre glissante, planning et caméra |
| `sensor.<dev>_manuel_total_24h` | sensor | fenêtre glissante, origine manuelle |
| `sensor.<dev>_auto_journalier` | sensor % | proportion automatique du jour |
| `sensor.<dev>_manuel_journalier` | sensor % | proportion manuelle du jour |
| `sensor.<dev>_auto_24h` | sensor % | proportion automatique sur 24 h |
| `sensor.<dev>_manuel_24h` | sensor % | proportion manuelle sur 24 h |
| `switch.<dev>_plafond_24h` | switch | coupe le refus sur le quota, comptage intact |
| `button.<dev>_raz_total_journalier` | button | remet les compteurs du jour à zéro |
| `button.<dev>_raz_cumul_24h` | button | remplit les deux seaux, cumul 24 h à zéro |
| `sensor.<dev>_quota_restant` | sensor | jetons restants |
| `number.<dev>_quota_24h` | number `mode: box` | capacité du seau, saisie entière (défaut 25) |
| `number.<dev>_anti_glouton` | number `mode: box` | intervalle minimal entre deux distributions, minutes (défaut 30) |
| `text_sensor.<dev>_last_verdict` | text_sensor | `idle`/`ok`/`quota`/`cooldown`/`slot_soon`/`disabled`/`bad_amount`/`no_time`/`timeout` |
| `text_sensor.<dev>_last_error` | text_sensor | dernière cause d'anomalie, historisée (`pas de confirmation du MCU (timeout)`, `défaut MCU: …`, `gamelle vide`, `coupure de courant détectée par le MCU`) |
| `binary_sensor.<dev>_feed_failed` | binary_sensor | une commande est partie, le MCU n'a pas confirmé |
| `sensor.<dev>_anti_glouton_restant` | sensor | minutes avant que l'anti-glouton autorise une distribution (0 = libre) |
| `sensor.<dev>_echecs_de_distribution` | sensor | portions non confirmées depuis minuit |
| `text_sensor.<dev>_last_feed_source` | text_sensor | `Plan N` ou `Demande externe` |
| `esphome.<dev>_request_feed` | service `portions` | **point d'entrée caméra** |
| `esphome.<dev>_add_scheduled_feed` | service | contrat carte |
| `esphome.<dev>_edit_scheduled_feed` | service | contrat carte |
| `esphome.<dev>_remove_scheduled_feed` | service | contrat carte |
| `esphome.<dev>_toggle_scheduled_feed` | service | contrat carte |
| `esphome.<dev>_dispense_food` | service | distribution manuelle, hors quota et hors anti-glouton |
| `esphome.<dev>_refresh_feed_plan` | service | no-op de compatibilité |

## Où s'appliquent le quota et l'anti-glouton

Les deux garde-fous sont évalués au même endroit (`feeder::decide`) pour les
deux chemins de distribution :

- **caméra** : service `esphome.<dev>_request_feed` (bloc `request_feed`) ;
- **planning** : boucle `interval: 20s`, avant chaque créneau dû.

Dans les deux cas le cooldown se mesure sur `last_feed_epoch`, posé à l'envoi de
la commande (réservation) et non au succès : un créneau ne peut donc pas
doubler une demande caméra, ni l'inverse.

Une demande caméra est en plus refusée quand un créneau du plan tombe dans les
`min_interval` prochaines minutes : verdict `slot_soon`. Sans cette règle, la
caméra pouvait distribuer trente minutes avant une distribution programmée, soit
deux doses rapprochées.

La distribution manuelle (bouton ou service `dispense_food`) est un contournement
complet :

- elle ne touche pas `last_feed_epoch`, donc elle ne prolonge ni ne réarme le
  cooldown en cours, qui garde son échéance ;
- elle ne débite pas le seau 24 h, donc elle ne retire rien au planning ni à la
  caméra ;
- elle compte dans le total du jour, comme toute portion réellement sortie.

## Quatre compteurs, deux familles

Deux origines, chacune avec un compteur du jour et un seau glissant.

Automatique, alimenté par le planning et la caméra :

- `total_journalier` moins `manuel_total_journalier`, dit `auto_total_journalier` ;
- `auto_total_24h`, le seau débité par chacune de ces distributions. C'est le
  seul compteur qui peut refuser une demande.

Manuel, alimenté par le bouton natif et par le service `dispense_food` :

- `manuel_total_journalier` ;
- `manuel_total_24h`, seau de même capacité et de même recharge, jamais consulté
  avant une distribution, donc purement informatif.

`total_journalier` et `total_24h` sont les sommes, et les quatre proportions
sont calculées sur ces sommes, avec 0 quand le dénominateur est nul.

Les compteurs du jour sont persistés et remis à zéro au changement de jour
local, jamais pendant un démarrage : l'horloge n'est pas encore synchronisée à
ce moment-là, la comparaison exige donc une année plausible.

Le jour se déduit du journal horodaté, pas d'une globale restaurée : si un
évènement postérieur à minuit existe, on est déjà dans la journée et rien n'est
réarmé. C'est ce qui empêche un redémarrage en cours de journée de rendre de
nouveau dus des créneaux déjà servis. Le vrai changement de jour réarme tous les
statuts à 255, sans exception, `slot_due` exigeant cette valeur.

Le cumul 24 h n'est pas un seau qui se recharge : c'est la somme des évènements
horodatés encore dans les 86400 dernières secondes. Il baisse donc tout seul, à
la seconde, quand une distribution sort de la fenêtre.

La quantité confirmée est celle que l'ESP a demandée. `outfood_num` (siid 4,
piid 4) n'est qu'un repli : au repos le MCU y republie son réglage interne, qui
n'est pas la dernière dose sortie.

Sans horloge valide (`now_e == 0`), `request_feed` refuse avec `no_time`
plutôt que de décider sur un temps faux.

Un créneau dont la fenêtre de rattrapage est dépassée est marqué `1` (échec)
par la boucle, pour que la carte dise la vérité au lieu d'afficher « à venir ».

## Automatisations après bascule (fait le 2026-12-04)

- `automation.distribution_camera` : remplacer `esphome.feeder_dispense_food`
  par `esphome.feeder_request_feed` (l'ESP décide).
- `automation.anti_glouton` + `timer.minuteur_distribution_camera` : supprimés,
  l'anti-glouton est dans l'ESP.
- `automation.limitation_distributeur` + `binary_sensor.limite_distributeur_croquettes`
  + `automation.reset_planning_distributeur` : supprimés, le quota est dans
  l'ESP. Le réarmement de minuit disparaît avec eux.
- `select.pet_feeder_schedule_engine` : disparaît (plus de mode MCU). Vérifier
  qu'aucune automatisation ne le lit avant de flasher.

## Ce qu'il faut auditer avant la bascule

1. Toutes les références à `select.pet_feeder_schedule_engine` et à
   `switch.pet_feeder_feeding_distribution` dans les automatisations et
   tableaux de bord (`grep` sur `/opt/homeassistant/config`).
2. La configuration réelle de la carte dans le dashboard (quel `switch` est
   câblé aujourd'hui, et si `actions.toggle` est utilisé).
3. Les automatisations qui lisent le total du jour (le sens change : c'est un
   cumul calendaire d'affichage, plus un moyen de limite).


## État après bascule (2026-12-04)

- Firmware v2 flashé par OTA (`INFO OTA successful`), port OTA **8266**
  (et non 3232 : c'est l'ancienne plateforme `ota` qui écoute).
- Une seule entité de l'ancien firmware a disparu : `select.pet_feeder_schedule_engine`
  (aucune référence, vérifié par audit).
- Les nouvelles entités prennent le préfixe de l'aire HA
  (`salle_a_manger_pet_feeder_*`) parce que l'appareil a été renommé ainsi dans HA.
  Les entités existantes gardent leur `entity_id` (`feeder_*`, `pet_feeder_*`).
- Les automatisations n'ont pas été modifiées et continuent de résoudre leurs entités.

## Le polling MIoT : ce qui se passait vraiment

Le polling **fonctionne**. Trame réelle capturée en `miot: VERBOSE` :

```
[D][miot:198]: Queuing MCU command 'get_properties 2 6 8 1 11 2'
[V][miot:123]: Received MCU message 'result 2 6 0 0 8 1 0 6 11 2 0 0 0 0 0 0 0 96 0 0 0 16 0 0'
```

Trois propriétés demandées, trois réponses correctes au format
`<siid> <piid> <code> <value>`, puis **du padding** (`0 0 0 0 0 96 0 0 0 16 0 0`)
que la lib décode comme des propriétés sans composant :

```
[W][miot:260]: Received property value without component: 0 0 0
[W][miot:260]: Received property value without component: 0 96 0
[W][miot:260]: Received property value without component: 0 16 0
```

Ces avertissements portent sur le padding, pas sur les valeurs : les capteurs se
remplissent bien (`'Food Level' >> 'Normal'`, `'Feeder Clean Timer' >> 6 d`).
Le `miot_poll: false` historique était donc un contournement du **bruit de log**,
pas d'une panne de lecture. Une première analyse avait conclu le contraire, elle
était fausse.

Réglage retenu : polling actif sur tous les capteurs d'état, à
`miot_poll_interval: 300` (5 min), pour rafraîchir sans noyer les logs.
Restent en `miot_poll: false` uniquement `Indicator Lights`, `Child Lock` et
`Device Country`, qui sont pilotés et non lus.

Effet mesuré après flash : 10 entités `unknown` → 1 seule, `event.feeder_power_loss`,
qui ne se remplit qu'à une coupure de courant réelle.
