#!/usr/bin/env python3
"""Génère la variante « tableau de bord » depuis firmware/common.yaml.

ESPHome ne sait pas inliner une cible C++ de `includes:`, donc la version
dashboard est un fichier autonome + feeder_core.h. Ce script le régénère à
partir de la source de vérité pour éviter les divergences.

    python3 tools/gen_dashboard.py                      # modèle publiable
    python3 tools/gen_dashboard.py --name feeder --ip 192.168.0.12 --out ../esphome/feeder.local.yaml

Les cinq secrets deviennent des !secret directs, et les substitutions
réseau restent paramétrables en tête de fichier.
"""
import argparse
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
COMMON = ROOT / "firmware" / "common.yaml"

SECRETS = [
    ("    password: ${ota_password}", "    password: !secret feeder_ota_password"),
    ("  ssid: ${wifi_ssid}\n  password: ${wifi_password}",
     "  ssid: !secret wifi_ssid\n  password: !secret wifi_password"),
    ("    password: ${ap_password}", "    password: !secret feeder_ap_password"),
    ("    key: ${api_key}", "    key: !secret feeder_api_key"),
]

HEADER = """# =============================================================================
# Distributeur de croquettes Xiaomi (mmgg.feeder.fi1) - firmware ESPHome
#
# Fichier autonome pour le tableau de bord ESPHome : copier ce fichier et
# feeder_core.h dans le dossier de configuration, puis le sélectionner et
# cliquer sur Install.
#
# GÉNÉRÉ par tools/gen_dashboard.py depuis firmware/common.yaml.
# Ne pas éditer à la main : modifier la source puis régénérer.
#
# Secrets attendus dans le secrets.yaml du tableau de bord :
#   wifi_ssid, wifi_password, feeder_ap_password,
#   feeder_api_key (32 octets en base64), feeder_ota_password
#
# Principe : l'ESP est la seule autorité. Le planning, le quota et
# l'anti-glouton vivent ici ; le microcontrôleur du distributeur redevient un
# simple actionneur.
# =============================================================================

substitutions:
  device_name: {name}
  # Nom affiché distinct de celui de l'appareil en service : deux appareils
  # homonymes dans le tableau de bord sont impossibles à distinguer.
  friendly_name: {friendly}
  tz: Europe/Paris
  # Adaptez à votre réseau.
  static_ip: "{ip}"
  gateway: "{gateway}"
  subnet: "255.255.255.0"
  dns1: "{gateway}"
  # Report maximal d'un creneau non servi : il repart des que le quota 24 h
  # le permet, tant qu'on est dans la fenetre.
  report_min: "60"
  # Capacite du seau a jetons = plafond de portions sur 24 h glissantes.
  quota_portions: "25"
  # Delai au-dela duquel une distribution commandee est consideree perdue.
  feed_timeout_s: "60"
  default_plan: "0,5,45,2,255 1,8,45,2,255 2,11,45,2,255 3,14,45,2,255 4,17,45,2,255 5,20,45,2,255"

"""


def body() -> str:
    src = COMMON.read_text(encoding="utf-8")
    b = src[src.index("esphome:\n"):]
    b = b[: b.index("substitutions:\n")] + b[b.index("globals:\n"):]
    for a, repl in SECRETS:
        if a not in b:
            sys.exit(f"motif introuvable dans common.yaml : {a!r}")
        b = b.replace(a, repl, 1)
    return b


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", default="pet-feeder")
    ap.add_argument("--friendly", default=None)
    ap.add_argument("--ip", default="192.168.1.12")
    ap.add_argument("--gateway", default="192.168.1.1")
    ap.add_argument("--out", default=str(ROOT / "esphome" / "pet-feeder.yaml"))
    a = ap.parse_args()

    friendly = a.friendly or ("Pet Feeder" if a.name == "feeder" else "Pet Feeder (dev)")
    out = pathlib.Path(a.out)
    out.write_text(
        HEADER.format(name=a.name, friendly=friendly, ip=a.ip, gateway=a.gateway) + body(),
        encoding="utf-8",
    )
    print(f"{out} : {out.stat().st_size} octets")


if __name__ == "__main__":
    main()
