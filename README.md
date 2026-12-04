# pet-feeder-esphome

Firmware ESPHome pour le distributeur Xiaomi Smart Pet Food Feeder (`mmgg.feeder.fi1`),
où **l'ESP est la seule autorité** : le planning, le quota et l'anti-glouton vivent
dans l'ESP, et le microcontrôleur du distributeur redevient un simple actionneur.

Ce dépôt est une réécriture de la configuration d'origine fournie par
[esphome-miot](https://github.com/dhewg/esphome-miot), avec laquelle il partage le
protocole de dialogue et les entités. Il reste compatible avec la carte Lovelace
[dispenser-schedule-card](https://github.com/cristianchelu/dispenser-schedule-card).

## Origine, crédits et compatibilité

Rien de tout cela n'existerait sans deux projets amont :

- **[dhewg/esphome-miot](https://github.com/dhewg/esphome-miot)** — le composant
  ESPHome qui parle le protocole série MIoT, et la configuration de référence
  [`config/mmgg.feeder.fi1.yaml`](https://github.com/dhewg/esphome-miot/blob/main/config/mmgg.feeder.fi1.yaml)
  dont ce firmware est dérivé. Le composant est chargé tel quel via
  `external_components: source: github://dhewg/esphome-miot@main`, sans patch.
- **[cristianchelu/dispenser-schedule-card](https://github.com/cristianchelu/dispenser-schedule-card)**
  — la carte Lovelace qui affiche et édite le planning. Ce firmware **conserve
  volontairement son contrat** (voir [docs/contrat-ha.md](docs/contrat-ha.md)) :
  la carte fonctionne sans modification.
- **[Spécification MIoT du modèle](https://home.miot-spec.com/spec/mmgg.feeder.fi1)**
  — la référence des `siid`/`piid` utilisés ici, relevée dans
  [docs/protocole-miot.md](docs/protocole-miot.md).

## Ce qui change par rapport à la configuration d'origine

| Point | Configuration amont | Ce dépôt |
|---|---|---|
| Planning | écrit dans le MCU, relu par une trame opaque (`5/12`) | persisté en NVS dans l'ESP, au format de la carte |
| Décodage du plan | `strtok`/`atoi` sur la trame du MCU | supprimé : plus de trame à interpréter |
| Quota | compteur journalier remis à zéro à minuit | seau à jetons sur 24 h glissantes |
| Heure | Home Assistant uniquement | Home Assistant, SNTP en secours |
| Décision de distribuer | répartie entre HA et le MCU | une seule fonction, dans l'ESP (`feeder::decide`) |
| Anti-glouton | timer Home Assistant | dans l'ESP, exposé en secondes et en `MM:SS` |

Le détail des décisions et de leurs raisons est dans [PLAN.md](PLAN.md).

## Structure

```
firmware/
  feeder_core.h     logique métier pure (plan, seau à jetons, verdict), testable sans ESPHome
  common.yaml       le firmware : entités, services, boucle de décision
  feeder-dev.yaml   entrée de compilation sans secrets, à ne jamais flasher
  feeder.yaml       entrée de production (utilise secrets.yaml)
tools/
  test_core.cpp     vérification exécutable du core
docs/
  protocole-miot.md ce que le composant miot expose, avec des trames réelles
  contrat-ha.md     entités et services dont dépendent HA et la carte
patches/
  README.md         comment corriger un dépôt amont proprement, si un jour c'est nécessaire
```

## Vérifier la logique sans matériel

```bash
cd tools
g++ -std=c++17 -Wall -Wextra -I../firmware test_core.cpp -o /tmp/test_core && /tmp/test_core
```

Doit afficher `TOUT OK`. Couvre le parsing du plan, les garde-fous d'édition, la
monotonie du seau à jetons, les verdicts et la fenêtre de rattrapage.

## Compiler et flasher

Copiez `firmware/` sur votre hôte ESPHome, puis :

```bash
# validation du schéma et du C++
esphome config  feeder-dev.yaml
esphome compile feeder-dev.yaml

# production : renseignez d'abord secrets.yaml
esphome compile feeder.yaml
esphome upload  feeder.yaml --device <ip-du-distributeur>
```

Deux pièges rencontrés, notés pour la postérité :

- `esphome upload` **ne recompile pas** : il rejoue le dernier binaire. Après une
  modification du YAML, toujours `compile` puis `upload`, sinon on reflashe
  l'ancien firmware en croyant tester le nouveau.
- Le port OTA dépend de la plateforme déclarée : l'ancienne plateforme `ota`
  écoute sur **8266**, `ota: platform: esphome` sur **3232**. Tester le mauvais
  port donne `Connection refused` alors que l'OTA fonctionne.

## secrets.yaml

Aucun secret n'est versionné : les deux entrées tirent leurs valeurs de
`secrets.yaml`, comme n'importe quel appareil ESPHome.

Pour `feeder.yaml` (production) :

```
wifi_ssid
wifi_password
feeder_ap_password
feeder_api_key          # 32 octets encodés en base64
feeder_ota_password
```

Pour `feeder-dev.yaml`, les secrets de production ne sont jamais réutilisés :

```
wifi_ssid               # partagés
wifi_password
feeder_dev_ap_password
feeder_dev_api_key      # 32 octets encodés en base64
feeder_dev_ota_password
```

Génération d'une clé API valide : `openssl rand -base64 32`. ESPHome refuse une
clé nulle ou de mauvaise longueur.

## Compatibilité Home Assistant

Les `entity_id` sont dérivés du nom d'appareil. En production le nom reste
`feeder`, donc les entités existantes (`sensor.feeder_raw_feed_plan`,
`switch.pet_feeder_feeding_distribution`, etc.) sont conservées et les
automatisations continuent de fonctionner sans retouche. Voir
[docs/contrat-ha.md](docs/contrat-ha.md) pour la liste exacte et les écarts.

## Licence

MIT, voir [LICENSE](LICENSE). Le composant `esphome-miot` et la carte
`dispenser-schedule-card` restent sous leurs licences respectives ; ce dépôt ne
les redistribue pas.
