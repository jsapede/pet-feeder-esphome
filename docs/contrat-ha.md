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
- **statuts** : `0` distribué, `1` échec, `254` en cours, `255` à venir.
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
- `sensor.feeder_dispensed_today` alimente un `utility_meter` « Portions
  quotidiennes » et le helper `threshold` « limite distributeur croquettes »
  (upper 24.0), lui-même lu par `automation.limitation_distributeur`.
- Changer le `switch` de la carte vers `switch.feeder_feeding_schedule` est une
  modification de dashboard (deux blocs), pas de code.

## Entités et services exposés par v2

| entité / service | type | rôle |
|---|---|---|
| `sensor.<dev>_raw_feed_plan` | text_sensor | plan, format carte |
| `switch.<dev>_feeding_schedule` | switch | planning actif |
| `switch.<dev>_feeding_distribution` | switch | autorisation générale |
| `sensor.<dev>_dispensed_today` | sensor | cumul du jour (compat) |
| `sensor.<dev>_portions_24h` | sensor | consommé sur la fenêtre glissante |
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

## Deux compteurs, deux usages

`dispensed_today` compte tout ce qui est sorti depuis minuit, appuis manuels
compris. Il est persisté et remis à zéro au changement de jour local, jamais
pendant un démarrage : l'horloge n'est pas encore synchronisée à ce moment-là, la
comparaison exige donc une année plausible pour éviter un faux changement de jour
qui effacerait le total et réarmerait tous les créneaux.

`portions_24h` est le seau glissant sur 24 h. Seules la caméra et le planning le
débitent.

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
3. Les automatisations qui lisent `sensor.feeder_dispensed_today` (le sens
   change : ce sera un cumul calendaire d'affichage, plus un moyen de limite).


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
