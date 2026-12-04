# Ce que la lib miot expose réellement

Sources : `vendor/esphome-miot` (commit cloné le 2026-12-04), config de référence
`vendor/esphome-miot/config/mmgg.feeder.fi1.yaml`, spec
<https://home.miot-spec.com/spec/mmgg.feeder.fi1>.

## Le protocole

L'ESP dialogue avec le MCU en lignes ASCII terminées par `\r`, à 115200 bauds
(`uart: tx GPIO15 / rx GPIO13`). Le MCU interroge l'ESP en boucle avec
`get_down` ; l'ESP répond `down <commande>` et vide sa file
(`miot.cpp:412-420`). Les commandes utiles :

| commande | effet |
|---|---|
| `action <siid> <aiid> <piid> <valeur>` | action avec arguments, ex. `action 2 1 5 2` |
| `set_properties <siid> <piid> <valeur>` | écriture de propriété |
| `get_properties <siid> <piid> ...` | lecture (sondage) |
| `MIIO_net_change <état>` | annonce l'état réseau au MCU |

Réponses du MCU : `properties_changed ...`, `result ...`, `event_occured ...`
(orthographe du MCU), plus `time`, `net`, `model`, `error`.
Le parseur de la lib est **sûr** : `strtok_r` avec vérification de chaque jeton
(`miot.cpp:298-351`), longueur de ligne bornée à 512, abandon au timeout de
300 ms. Le problème de parsing n'est pas là.

## Propriétés du mmgg.feeder.fi1 relevées dans le YAML de référence

| siid/piid | sens | usage retenu en v2 |
|---|---|---|
| 2/1 | défauts (`0` aucun, `3` erreur, `5` timeout) | diagnostic |
| 2/6 | niveau de gamelle (`0` normal, `1` bas, `2` vide) | diagnostic |
| 3/1 | LEDs | config |
| 4/1 | **événement** feed success | déclenche le débit du seau |
| 4/2 | événement feed stats | ignoré |
| 4/3 | événement feed start | ignoré |
| 4/4 | dernière quantité distribuée (portions) | débit réel du quota |
| 4/5 | dernière source (`0..9` créneau, `255` manuel) | traçabilité |
| 4/8, 4/9 | couvercle, trappe | diagnostic |
| 5/5 | planning MCU actif (0/1) | **forcé à 0, jamais réécrit** |
| 5/12 | chaîne du plan MCU | **plus lue** (source du bug de parsing) |
| 6/1 | verrou enfant | config |
| 8/1, 11/2 | minuteurs nettoyage / dessiccant | diagnostic |
| 9/12 | décalage horaire du MCU (heures) | posé une fois, informatif |
| 9/13 | pays (255 = non défini) | posé une fois |
| 9/1 | **événement** coupure de courant | diagnostic |

## L'horloge du MCU

Le MCU peut demander l'heure à l'ESP (`time` / `time posix`) : la lib répond
depuis le `time` ESPHome courant (`miot.cpp:367-384`). Le MCU a donc une horloge
utilisable — c'est ce qui rendait le mode MCU viable, mais son planning n'est
réglable que par la rafale `5/6`, `5/7`, `5/8`, `5/9` et son fuseau ne se met à
jour que via `9/12`, d'où le décalage constaté et le contournement par un
planning ESP.

## Pourquoi le parsing actuel casse

`vendor/esphome-miot/config/mmgg.feeder.fi1.yaml:289-309` puis la version
recopiée depuis l'ancien firmware parsent à la main la chaîne du plan :

```cpp
char* token = strtok(x.data(), ",");
while (token != NULL) {
  int feed_id = atoi(token);
  token = strtok(NULL, ",");   // peut renvoyer NULL
  int hour = atoi(token);      // atoi(NULL) : lecture à l'adresse 0
  ...
}
```

Trois défauts cumulés :

1. `atoi(NULL)` n'est pas un crash sur ESP8266 (pas de MMU) : la lecture à
   l'adresse 0 renvoie des octets du vecteur de reset, donc des valeurs
   absurdes — le créneau est écrit avec n'importe quoi, silencieusement. C'est
   le symptôme « ça marche mal mais ça ne plante pas ».
2. Le format est supposé être un multiple exact de 5 champs ; un enregistrement
   tronqué ou un séparateur inattendu désaligne **tous** les suivants.
3. `fid` n'est pas borné avant `1 << fid` sur un `uint16_t` (ancien firmware,
   793) : au-delà de 15, comportement indéfini.

Conséquence pour v2 : on ne reparse plus de trame. Le plan est une chaîne
persistée en NVS, au format de la carte, et le parseur (`plan_parse`) est
borné, testé, et n'écrit rien tant qu'un enregistrement n'est pas complet.

## Ce qui reste non vérifié

- Le format exact renvoyé par le MCU pour `5/12` n'a pas été observé en direct :
  la trame n'est pas journalisée (`miot: WARN` masque le DEBUG). Le firmware v2
  n'en dépend plus, donc ce point n'est plus bloquant — il ne le redeviendrait
  que si l'on voulait réimporter un plan existant depuis le MCU.
- Le comportement du MCU si l'on retire **toutes** ses entrées de planning
  (au lieu de simplement désactiver `5/5`) n'a pas été testé. v2 se contente de
  `5/5 = 0` à chaque démarrage, ce qui suffit à l'empêcher de distribuer.
