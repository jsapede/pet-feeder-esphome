# patches/

Modifications des dépôts amont (`vendor/`), au format `git diff`.

`vendor/` n'est jamais édité en place de façon durable : il est cloné puis
patché à la demande, ce qui permet de voir exactement ce que l'on a changé et
de le rejouer sur une nouvelle version amont.

## Produire un patch

```bash
cd vendor/dispenser-schedule-card
# ... modification ...
git diff > ../../patches/dispenser-schedule-card/$(date +%F)-sujet.patch
git checkout .          # vendor redevient propre
```

## Appliquer

```bash
git -C vendor/dispenser-schedule-card apply ../../patches/dispenser-schedule-card/*.patch
```

## État actuel

Aucun patch. Le firmware v2 conserve le contrat attendu par la carte
(`docs/contrat-ha.md`), et le bug de parsing de la trame MCU a été supprimé
côté firmware plutôt que corrigé côté amont.
