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

inline bool plan_add(Slot *s, int &n, int hour, int minute, int portions) {
  if (n >= MAX_SLOTS || !valid_hm(hour, minute) || !valid_portions(portions)) return false;
  int id = next_free_id(s, n);
  if (id < 0) return false;
  s[n++] = Slot{id, hour, minute, portions, 255};
  return true;
}

inline bool plan_edit(Slot *s, int n, int id, int hour, int minute, int portions) {
  if (!valid_hm(hour, minute) || !valid_portions(portions)) return false;
  for (int i = 0; i < n; ++i)
    if (s[i].id == id) {
      s[i].hour = hour; s[i].minute = minute; s[i].portions = portions; s[i].status = 255;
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

constexpr int MAX_EVENTS = 24;
constexpr size_t JOURNAL_LEN = 512;  // max_restore_data_length de la globale
constexpr uint32_t WINDOW_S = 86400u;

struct FeedEvent {
  uint32_t ts = 0;       // epoch UTC, 0 = emplacement libre
  uint8_t portions = 0;  // 1..9
  bool manual = false;
};

// Somme des portions de la fenêtre, séparée par origine. Le manuel ne
// consomme pas le quota du programme : il n'est là que pour l'affichage.
inline int journal_sum(const FeedEvent *ev, int n, uint32_t now, bool manual) {
  int total = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0 || ev[i].manual != manual) continue;
    // Une horodate future (horloge revenue en arrière) reste dans la fenêtre.
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) > WINDOW_S) continue;
    total += ev[i].portions;
  }
  return total;
}

// Empile un évènement. Retourne l'index utilisé, ou -1 si la plus ancienne
// a dû être écrasée (journal plein).
inline int journal_push(FeedEvent *ev, int n, uint32_t ts, int portions, bool manual) {
  if (n <= 0 || ts == 0) return -1;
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
  ev[slot].portions = (uint8_t)(portions > 0 ? (portions > 9 ? 9 : portions) : 1);
  ev[slot].manual = manual;
  return overwrote ? -1 : slot;
}

// Vide les entrées sorties de la fenêtre. Appelé avant d'écrire, pour que la
// chaîne persistée ne contienne que les 24 h utiles.
inline void journal_prune(FeedEvent *ev, int n, uint32_t now) {
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0) continue;
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) > WINDOW_S) ev[i].ts = 0;
  }
}

// Plus ancienne entrée encore dans la fenêtre. Retourne 0 s'il n'y en a
// aucune. C'est elle qui décidera du prochain instant où le cumul doit
// baisser : son horodatage + 24 h.
inline uint32_t journal_oldest(const FeedEvent *ev, int n, uint32_t now, bool manual) {
  uint32_t best = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0 || ev[i].manual != manual) continue;
    if (now >= ev[i].ts && (uint32_t)(now - ev[i].ts) > WINDOW_S) continue;
    if (best == 0 || ev[i].ts < best) best = ev[i].ts;
  }
  return best;
}

// Format persisté : "ts:portions:manuel;ts:portions:manuel". Compact, relu
// au boot, et accepté tel quel par le service seed_journal.
inline void journal_format(const FeedEvent *ev, int n, char *out, size_t outsz) {
  if (outsz == 0) return;
  out[0] = '\0';
  size_t o = 0;
  for (int i = 0; i < n; ++i) {
    if (ev[i].ts == 0) continue;
    int w = snprintf(out + o, outsz - o, "%s%u:%u:%u", o ? ";" : "",
                     (unsigned)ev[i].ts, (unsigned)ev[i].portions,
                     ev[i].manual ? 1u : 0u);
    if (w < 0 || (size_t)w >= outsz - o) {
      out[o] = '\0';
      break;
    }
    o += (size_t)w;
  }
}

// Relit le format ci-dessus. Chaque token est validé avant usage : une
// chaîne tronquée ou corrompue s'arrête proprement sans planter l'ESP.
inline int journal_parse(const char *s, FeedEvent *ev, int maxn) {
  int n = 0;
  if (s == nullptr) return 0;
  const char *p = s;
  while (*p && n < maxn) {
    char *end = nullptr;
    unsigned long ts = strtoul(p, &end, 10);
    if (end == p || *end != ':') break;
    p = end + 1;
    unsigned long portions = strtoul(p, &end, 10);
    if (end == p || *end != ':') break;
    p = end + 1;
    unsigned long manual = strtoul(p, &end, 10);
    if (end == p) break;
    p = end;
    if (*p == ';') ++p;
    if (ts == 0 || portions == 0) continue;
    ev[n].ts = (uint32_t)ts;
    ev[n].portions = (uint8_t)(portions > 9 ? 9 : portions);
    ev[n].manual = manual != 0;
    ++n;
  }
  return n;
}

// ---- Décision ------------------------------------------------------------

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

// Un créneau de plan est dû si son heure est passée depuis au plus `grace_min`,
// jamais exécuté (255) et non suspendu manuellement.
inline bool slot_due(const Slot &s, int min_of_day, int grace_min) {
  if (slot_empty(s) || s.status != 255) return false;
  int at = s.hour * 60 + s.minute;
  return min_of_day >= at && (min_of_day - at) <= grace_min;
}

}  // namespace feeder
