#pragma once
//
// Logique métier du distributeur, indépendante d'ESPHome.
// Compilable et testable sur un PC : voir tools/test_core.cpp
//
// Deux invariants à ne jamais casser :
//   1. Une chaîne de plan mal formée ne doit jamais corrompre l'état : le
//      parseur s'arrête sur le premier enregistrement incomplet et sort.
//   2. Une distribution sort du cumul 24 h d'un coup, à son heure exacte,
//      24 h après avoir eu lieu. Aucun prorata, aucune recharge continue :
//      c'est un journal horodaté, pas un seau à jetons.
//
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace feeder {

constexpr int MAX_SLOTS = 10;   // limite de la carte HA
constexpr int PLAN_LEN = 256;   // max_restore_data_length d'une std::string ESPHome

struct Slot {
  int id = 255;
  int hour = 255;    // 255 = emplacement vide
  int minute = 0;
  int portions = 0;
  int status = 255;  // 0=distribué 1=échec 254=en cours 255=à venir
};

inline bool slot_empty(const Slot &s) { return s.hour == 255; }

inline bool valid_hm(int hour, int minute) { return hour >= 0 && hour < 24 && minute >= 0 && minute < 60; }
inline bool valid_portions(int p) { return p >= 1 && p <= 30; }

// Lit "0,5,45,2,255 1,8,45,2,255" (virgules et/ou espaces et/ou ';').
// Retourne le nombre d'enregistrements complets lus ; ignore le dernier
// enregistrement s'il est incomplet.
inline int plan_parse(const char *plan, Slot *out, int max) {
  if (!plan) return 0;
  int n = 0;
  const char *p = plan;
  while (*p && n < max) {
    int v[5] = {0, 0, 0, 0, 0};
    int got = 0;
    while (got < 5) {
      while (*p == ' ' || *p == ',' || *p == ';' || *p == '\t') ++p;
      if (!*p) break;
      char *end = nullptr;
      long x = strtol(p, &end, 10);
      if (end == p) { p = end; break; }   // caractère non numérique : on arrête
      v[got++] = static_cast<int>(x);
      p = end;
    }
    if (got < 5) break;                   // enregistrement incomplet : on n'écrit rien
    out[n++] = Slot{v[0], v[1], v[2], v[3], v[4]};
  }
  return n;
}

// Reconstruit la chaîne attendue par la carte : "id,h,m,p,s id,h,m,p,s".
inline void plan_format(const Slot *s, int n, char *out, size_t len) {
  if (!out || len == 0) return;
  out[0] = '\0';
  size_t used = 0;
  for (int i = 0; i < n; ++i) {
    if (slot_empty(s[i])) continue;
    char tmp[32];
    int l = snprintf(tmp, sizeof tmp, "%s%d,%d,%d,%d,%d", used ? " " : "", s[i].id,
                     s[i].hour, s[i].minute, s[i].portions, s[i].status);
    if (l <= 0 || used + static_cast<size_t>(l) + 1 > len) break;
    memcpy(out + used, tmp, static_cast<size_t>(l) + 1);
    used += static_cast<size_t>(l);
  }
}

inline int next_free_id(const Slot *s, int n) {
  for (int id = 0; id < MAX_SLOTS + 1; ++id) {
    bool used = false;
    for (int i = 0; i < n; ++i)
      if (s[i].id == id) { used = true; break; }
    if (!used) return id;
  }
  return -1;
}

// Un créneau créé ou déplacé vers une heure déjà passée ne doit pas tirer
// rétroactivement : il est marqué traité pour aujourd'hui et repart au reset
// de minuit. `min_of_day` < 0 (horloge inconnue) désactive la règle.
// Codes de statut portés dans `raw_feed_plan` :
//   255 à venir  254 en cours  0 distribué  1 échec
//   2 ignoré (créé ou déplacé dans le passé)  3 abandonné par l'anti-glouton
inline uint8_t plan_status_for(int hour, int minute, int min_of_day) {
  if (min_of_day >= 0 && hour * 60 + minute < min_of_day) return 2;
  return 255;
}

inline bool plan_add(Slot *s, int &n, int hour, int minute, int portions,
                     int min_of_day = -1) {
  if (n >= MAX_SLOTS || !valid_hm(hour, minute) || !valid_portions(portions)) return false;
  int id = next_free_id(s, n);
  if (id < 0) return false;
  s[n++] = Slot{id, hour, minute, portions, plan_status_for(hour, minute, min_of_day)};
  return true;
}

inline bool plan_edit(Slot *s, int n, int id, int hour, int minute, int portions,
                      int min_of_day = -1) {
  if (!valid_hm(hour, minute) || !valid_portions(portions)) return false;
  for (int i = 0; i < n; ++i)
    if (s[i].id == id) {
      s[i].hour = hour; s[i].minute = minute; s[i].portions = portions;
      // Un créneau déjà distribué aujourd'hui le reste : changer son heure ou
      // sa dose ne doit pas rejouer la dose, sinon la fenêtre de report le
      // rendrait de nouveau dû dans l'heure.
      if (s[i].status != 254) s[i].status = plan_status_for(hour, minute, min_of_day);
      return true;
    }
  return false;
}

inline bool plan_remove(Slot *s, int &n, int id) {
  for (int i = 0; i < n; ++i)
    if (s[i].id == id) {
      for (int j = i; j < n - 1; ++j) s[j] = s[j + 1];
      if (n > 0) s[--n] = Slot{};
      return true;
    }
  return false;
}

// Bascule 255 <-> 1 (l'entrée reste présente, seule son activation change).
inline bool plan_toggle(Slot *s, int n, int id) {
  for (int i = 0; i < n; ++i)
    if (s[i].id == id) {
      s[i].status = (s[i].status == 1) ? 255 : 1;
      return true;
    }
  return false;
}

// Reset de minuit : tout créneau repart "à venir". Le statut ne doit pas
// survivre à la journée, sinon un échec de la veille condamne le créneau pour
// toujours (slot_due exige 255).
inline void plan_reset_status(Slot *s, int n) {
  for (int i = 0; i < n; ++i)
    s[i].status = 255;
}

// ---- Journal glissant 24 h -----------------------------------------------
// On stocke l'horodatage exact de chaque distribution confirmée. Le cumul
// 24 h est la somme des évènements postérieurs à now - 86400 : une entrée
// sort de la somme d'un coup, à l'heure où elle a eu lieu, 24 h plus tôt.
// C'est ce qui rend le cumul exact et le fait baisser même quand le chat
// ne mange pas. Un seau à jetons, lui, oublie au prorata du temps.
//
// Capacité : 24 entrées couvrent 6 repas par jour plus les distributions
// caméra. En cas de saturation, la plus ancienne est écrasée et l'appelant
// en est averti (-1) pour le signaler dans le log.

// Capacite du journal : 58, bornee par le budget NVS (4 + 58*3 = 178 octets,
// sous les 180 d'une cle ESP8266) et non par le quota. Le quota reglable va
// jusqu'a 60, mais une journee a 60 distributions reste theorique : 58
// couvre tres largement l'usage reel en gardant une precision a la seconde.
// Sous-dimensionner ecraserait des entrees encore dans la fenetre et ferait
// mentir le cumul.
constexpr int MAX_EVENTS = 58;
constexpr uint32_t WINDOW_S = 86400u;

// Une distribution = un horodatage et une quantite. La somme sur 24 h est
// celle des evenements dont l'ecart a now est inferieur a 86400 s : une
// entree sort donc a la seconde pres ou elle est entree, comme le couple
// states/ages de sensor.statistics.
struct FeedEvent {
  uint32_t ts = 0;       // epoch UTC, 0 = emplacement libre
  uint8_t portions = 0;  // 1..9
  bool manual = false;
};

// Etat vivant, declare ici et non dans les `globals:` d'ESPHome : un global
// non restaure est alloue en local dans setup(), donc invisible depuis les
// lambdas. Une variable inline de header a une portee fichier.
inline FeedEvent journal[MAX_EVENTS] = {};

// Somme des portions de la fenetre, separee par origine. Le manuel ne
// consomme pas le quota du programme : il n'est la que pour l'affichage.
inline int journal_sum(const FeedEvent *ev, int n, uint32_t now, bool manual) {
  int total = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0 || ev[i].manual != manual) continue;
    // Une horodate future (horloge revenue en arriere) reste dans la fenetre.
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) >= WINDOW_S) continue;
    total += ev[i].portions;
  }
  return total;
}

// Empile un evenement. Retourne son index, ou -1 si la plus ancienne a du
// etre ecrasee (journal plein). A 6 repas par jour il faudrait trois jours
// pleins sans trou pour y arriver.
inline int journal_push(FeedEvent *ev, int n, uint32_t ts, int portions, bool manual) {
  if (n <= 0 || ts == 0 || portions <= 0) return -1;
  int slot = -1;
  for (int i = 0; i < n; ++i)
    if (ev[i].ts == 0) {
      slot = i;
      break;
    }
  bool overwrote = false;
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < n; ++i)
      if (ev[i].ts < ev[slot].ts) slot = i;
    overwrote = true;
  }
  ev[slot].ts = ts;
  ev[slot].portions = (uint8_t)(portions > 9 ? 9 : portions);
  ev[slot].manual = manual;
  return overwrote ? -1 : slot;
}

// Instant ou le cumul perd son evenement le plus ancien, a la seconde pres.
// 0 s'il n'y a rien a faire expirer. C'est l'equivalent de ages[0] + max_age.
inline uint32_t journal_next_drop(const FeedEvent *ev, int n, uint32_t now) {
  uint32_t best = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0) continue;
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) >= WINDOW_S) continue;
    if (best == 0 || ev[i].ts < best) best = ev[i].ts;
  }
  return best == 0 ? 0 : best + WINDOW_S;
}

// Persistance : l'ESP8266 ne laisse que 180 octets par cle, et un journal de
// 58 evenements a la seconde n'y tient qu'au prix d'un format serre. On ne
// stocke donc PAS les evenements mais des TOTAUX HORAIRES : au plus 24 heures
// x 2 origines, 2 octets chacune, soit 97 octets au pire et beaucoup moins en
// pratique (les heures sans distribution sont omises).
//
// Au redemarrage, chaque total est replace a la fin de son heure (UTC). Le
// cumul 24 h reste juste en quantite ; seule l'heure d'expiration est
// arrondie a pres d'une heure, ce qui est le compromis accepte : la
// persistance est un secours, le journal vivant garde la seconde.
constexpr uint8_t BUCKET_MAGIC = 0x80;
constexpr size_t BUCKET_MAX_LEN = 1 + 64 * 2;  // 129 octets

inline void bucket_pack(const FeedEvent *ev, int n, uint32_t now,
                        std::string &out) {
  out.clear();
  if (now == 0) return;
  uint32_t jour = now / 86400u;
  // [veille][heure] : une meme heure peut exister deux fois dans la fenetre
  // de 24 h (hier et aujourd'hui). Sans cette distinction, une tranche
  // d'hier serait datee d'aujourd'hui a la restauration et le total du jour
  // compterait des portions de la veille.
  uint8_t por[2][24] = {}, man[2][24] = {};
  for (int i = 0; i < n; ++i) {
    uint32_t ts = ev[i].ts;
    if (ts == 0) continue;
    if (now >= ts && (now - ts) >= WINDOW_S) continue;  // hors fenetre
    uint8_t j = (ts / 86400u) < jour ? 1 : 0;
    uint8_t h = (uint8_t)((ts % 86400u) / 3600u);
    uint16_t p = (uint16_t)(ev[i].manual ? man[j][h] : por[j][h]) + ev[i].portions;
    if (p > 63) p = 63;
    if (ev[i].manual)
      man[j][h] = (uint8_t)p;
    else
      por[j][h] = (uint8_t)p;
  }
  uint8_t cnt = 0;
  for (int j = 0; j < 2; ++j)
    for (int h = 0; h < 24; ++h) {
      if (por[j][h]) ++cnt;
      if (man[j][h]) ++cnt;
    }
  if (cnt > 64) cnt = 64;
  out.reserve(1 + (size_t)cnt * 2);
  out.push_back((char)(BUCKET_MAGIC | (cnt & 0x3F)));
  uint8_t ecrit = 0;
  for (int j = 0; j < 2 && ecrit < cnt; ++j) {
    for (int h = 0; h < 24 && ecrit < cnt; ++h) {
      uint8_t flag = (j == 1) ? 0x40 : 0x00;
      if (por[j][h]) {
        out.push_back((char)h);
        out.push_back((char)((por[j][h] & 0x3F) | flag));
        ++ecrit;
      }
      if (man[j][h] && ecrit < cnt) {
        out.push_back((char)h);
        out.push_back((char)((man[j][h] & 0x3F) | flag | 0x80));
        ++ecrit;
      }
    }
  }
}

// Reconstruit la table depuis les totaux horaires. Un total peut depasser la
// quantite d'une distribution reelle : on le fractionne en tranches de 9,
// seule valeur qu'un evenement sait porter.
inline int bucket_unpack(const uint8_t *s, size_t len, uint32_t now,
                         FeedEvent *ev, int maxn) {
  if (s == nullptr || len < 1 || now == 0) return 0;
  int n = s[0] & 0x3F;
  if ((size_t)n * 2 + 1 > len) n = (int)((len - 1) / 2);
  uint32_t day0 = (now / 86400u) * 86400u;
  int m = 0;
  for (int i = 0; i < n && m < maxn; ++i) {
    uint8_t h = (uint8_t)s[1 + (size_t)i * 2];
    uint8_t v = (uint8_t)s[2 + (size_t)i * 2];
    if (h > 23) continue;
    int p = v & 0x3F;
    if (p == 0) continue;
    uint32_t ts = day0 + (uint32_t)h * 3600u + 3599u;  // fin de l'heure
    if (v & 0x40) ts -= WINDOW_S;                     // tranche de la veille
    if (ts > now) ts -= WINDOW_S;                     // heure pas encore passee
    while (p > 0 && m < maxn) {
      int q = p > 9 ? 9 : p;
      ev[m].ts = ts;
      ev[m].portions = (uint8_t)q;
      ev[m].manual = (v & 0x80) != 0;
      ++m;
      p -= q;
    }
  }
  return m;
}

// Vue lisible pour l'affichage : "HHMM:P" par entree, M pour un manuel.
// L'heure locale est deduite de now et min_of_day, sans dependre du fuseau
// ni d'une bibliotheque de temps. La chaine est tronquee proprement et
// terminee par "+N" s'il reste des entrees : le total, lui, reste exact.
inline void journal_readable(const FeedEvent *ev, int n, uint32_t now,
                             int min_of_day, int total, char *out,
                             size_t outsz) {
  if (outsz == 0) return;
  int w = snprintf(out, outsz, "total=%d|", total);
  if (w < 0) { out[0] = '\0'; return; }
  size_t o = (size_t)w;
  uint32_t local = (uint32_t)min_of_day * 60u + (now % 60u);
  int shown = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0) continue;
    // Ne pas afficher une entree sortie de la fenetre : sinon la liste ne
    // somme plus le total annonce en tete.
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) >= WINDOW_S) continue;
    if (o + 16 >= outsz) {
      snprintf(out + o, outsz - o, "+%d", n - i);
      return;
    }
    uint32_t age = (now >= ev[i].ts) ? (now - ev[i].ts) : 0u;
    uint32_t sec = (local + 86400u - (age % 86400u)) % 86400u;
    w = snprintf(out + o, outsz - o, "%02u%02u:%u%s,", (unsigned)(sec / 3600u),
                 (unsigned)((sec / 60u) % 60u), (unsigned)ev[i].portions,
                 ev[i].manual ? "M" : "");
    if (w < 0) break;
    o += (size_t)w;
    ++shown;
  }
  (void)shown;
}

// Relit l'ancien format texte : "base;delta:portions:manuel;...". Chaque
// token est valide avant usage : une chaine tronquee ou corrompue s'arrete
// proprement sans planter l'ESP.
inline int journal_parse_text(const char *s, FeedEvent *ev, int maxn) {
  int n = 0;
  if (s == nullptr || *s == '\0') return 0;
  char *end = nullptr;
  unsigned long base = strtoul(s, &end, 10);
  if (end == s || base == 0) return 0;
  const char *p = end;
  while (*p && n < maxn) {
    if (*p != ';') break;
    ++p;
    unsigned long d = strtoul(p, &end, 10);
    if (end == p || *end != ':') break;
    p = end + 1;
    unsigned long por = strtoul(p, &end, 10);
    if (end == p || *end != ':') break;
    p = end + 1;
    unsigned long man = strtoul(p, &end, 10);
    if (end == p) break;
    p = end;
    if (por == 0) continue;
    ev[n].ts = (uint32_t)(base + d);
    ev[n].portions = (uint8_t)(por > 9 ? 9 : por);
    ev[n].manual = man != 0;
    ++n;
  }
  return n;
}

// Somme des portions par origine depuis `since` (minuit local). Sert a
// reconstruire les compteurs du jour a partir du journal, au demarrage et au
// changement de jour : le journalier ne doit pas dependre d'une globale
// restauree separement, sinon les deux totaux peuvent diverger apres un
// reboot (le 24 h se recalcule, le journalier non).
inline void journal_today(const FeedEvent *ev, int n, uint32_t since,
                          int &auto_p, int &manual_p) {
  auto_p = 0;
  manual_p = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0 || ev[i].ts < since) continue;
    if (ev[i].manual)
      manual_p += ev[i].portions;
    else
      auto_p += ev[i].portions;
  }
}

// Point d'entree unique : totaux horaires si le marqueur est present, ancien
// texte sinon (journal ecrit avant le passage aux buckets, relu tel quel).
// Les buckets sont des heures de la journee : ils ne peuvent pas etre
// reconstitues sans horloge, d'ou le retour -1 qui demande a l'appelant de
// reessayer une fois l'heure connue.
inline int journal_parse(const uint8_t *s, size_t len, FeedEvent *ev, int maxn,
                         uint32_t now) {
  if (s == nullptr || len == 0) return 0;
  if ((uint8_t)s[0] & 0x80) {
    if (now == 0) return -1;
    return bucket_unpack(s, len, now, ev, maxn);
  }
  char tmp[256];
  size_t c = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
  memcpy(tmp, s, c);
  tmp[c] = '\0';
  return journal_parse_text(tmp, ev, maxn);
}

enum class Verdict { OK, DISABLED, NO_TOKENS, TOO_SOON, SLOT_SOON, BAD_AMOUNT };

inline const char *verdict_str(Verdict v) {
  switch (v) {
    case Verdict::OK: return "ok";
    case Verdict::DISABLED: return "disabled";
    case Verdict::NO_TOKENS: return "quota";
    case Verdict::TOO_SOON: return "cooldown";
    case Verdict::SLOT_SOON: return "slot_soon";
    case Verdict::BAD_AMOUNT: return "bad_amount";
  }
  return "unknown";
}

// Minutes avant le prochain créneau du plan encore à distribuer, 0 s'il tombe
// maintenant, -1 s'il n'y en a aucun. Sert à interdire une distribution caméra
// juste avant une distribution programmée : deux doses coup sur coup n'ont
// pas de sens, c'est le même anti-glouton qui doit s'appliquer.
inline int minutes_before_next_slot(const Slot *s, int n, int min_of_day) {
  int best = -1;
  for (int i = 0; i < n; ++i) {
    if (slot_empty(s[i]) || s[i].status != 255) continue;
    int at = s[i].hour * 60 + s[i].minute;
    int d = at - min_of_day;
    if (d < 0) d += 1440;
    if (best < 0 || d < best) best = d;
  }
  return best;
}

// now_s = epoch UTC ; last_s = epoch de la dernière distribution (0 = jamais)
// next_slot_min = minutes avant le prochain créneau, -1 pour ignorer la règle
// (le planificateur doit passer -1, sinon un créneau se bloquerait lui-même).
// Le planificateur passe aussi min_interval_min = 0 : seule le quota 24 h
// bloque une distribution automatique, pas l'anti-glouton.
// remaining = portions encore disponibles sur la fenêtre de 24 h.
inline Verdict decide(bool enabled, int remaining, int portions, int64_t now_s,
                      int64_t last_s, uint32_t min_interval_min,
                      int next_slot_min = -1) {
  if (!valid_portions(portions)) return Verdict::BAD_AMOUNT;
  if (!enabled) return Verdict::DISABLED;
  if (last_s > 0 && now_s >= last_s &&
      static_cast<uint64_t>(now_s - last_s) < static_cast<uint64_t>(min_interval_min) * 60)
    return Verdict::TOO_SOON;
  // Distribution à la demande trop proche d'un créneau : on laisse le créneau
  // passer plutôt que de doubler la dose.
  if (next_slot_min >= 0 && next_slot_min <= static_cast<int>(min_interval_min))
    return Verdict::SLOT_SOON;
  if (remaining < portions) return Verdict::NO_TOKENS;
  return Verdict::OK;
}

// Un créneau de plan est dû si son heure est passée depuis au plus
// `window_min`, jamais exécuté (255) et non suspendu manuellement. La fenêtre
// couvre le report : un créneau bloqué par le quota 24 h repart dès que le
// cumul redescend, tant qu'on est dans la fenêtre.
inline bool slot_due(const Slot &s, int min_of_day, int window_min) {
  if (slot_empty(s) || s.status != 255) return false;
  int at = s.hour * 60 + s.minute;
  return min_of_day >= at && (min_of_day - at) <= window_min;
}

}  // namespace feeder
