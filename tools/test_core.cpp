// Vérification exécutable de firmware/feeder_core.h — g++ -std=c++17 -O1
//   g++ -std=c++17 -I../firmware ../firmware/feeder_core.h test_core.cpp -o test_core && ./test_core
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "feeder_core.h"

using namespace feeder;

static void test_parse(void) {
  Slot s[MAX_SLOTS];

  // cas nominal du système actuel (séparateur espace, virgules internes)
  int n = plan_parse("0,5,45,2,255 1,8,45,2,255", s, MAX_SLOTS);
  assert(n == 2);
  assert(s[0].id == 0 && s[0].hour == 5 && s[0].minute == 45 && s[0].portions == 2);
  assert(s[1].id == 1 && s[1].hour == 8);

  // séparateur virgule seule (format « carte » concaténé)
  n = plan_parse("0,10,30,5,0,1,12,0,10,255", s, MAX_SLOTS);
  assert(n == 2);
  assert(s[0].status == 0 && s[1].hour == 12 && s[1].portions == 10);

  // chaîne vide : aucun enregistrement, aucune écriture
  n = plan_parse("", s, MAX_SLOTS);
  assert(n == 0);

  // enregistrement incomplet : ignoré, pas de valeur inventée
  n = plan_parse("0,5,45,2", s, MAX_SLOTS);
  assert(n == 0);

  // déchet en fin de chaîne : les enregistrements complets sont conservés
  n = plan_parse("0,5,45,2,255 1,8", s, MAX_SLOTS);
  assert(n == 1);

  // ze ro : le parseur ne doit pas déborder du tableau
  char big[512];
  big[0] = '\0';
  for (int i = 0; i < 40; ++i) strcat(big, "9,1,2,3,4 ");
  n = plan_parse(big, s, MAX_SLOTS);
  assert(n == MAX_SLOTS);

  // aller-retour
  Slot t[MAX_SLOTS];
  int m = plan_parse("0,5,45,2,255 1,8,45,3,255", t, MAX_SLOTS);
  char out[PLAN_LEN];
  plan_format(t, m, out, sizeof out);
  assert(strcmp(out, "0,5,45,2,255 1,8,45,3,255") == 0);
  printf("parse/format: ok\n");
}

static void test_edit(void) {
  Slot s[MAX_SLOTS];
  int n = 0;
  assert(plan_add(s, n, 5, 45, 2));
  assert(plan_add(s, n, 8, 45, 2));
  assert(n == 2 && s[0].id == 0 && s[1].id == 1);

  // refus d'ajout invalide : état inchangé
  assert(!plan_add(s, n, 24, 0, 2));
  assert(!plan_add(s, n, 5, 60, 2));
  assert(!plan_add(s, n, 5, 0, 31));
  assert(n == 2);

  assert(plan_edit(s, n, 1, 9, 15, 4));
  assert(s[1].hour == 9 && s[1].minute == 15 && s[1].portions == 4);
  assert(!plan_edit(s, n, 7, 9, 0, 1));   // id inconnu

  // Un créneau déjà distribué (254) le reste après édition : sinon le report
  // d'une heure le rendrait de nouveau dû et la dose repartirait.
  s[1].status = 254;
  assert(plan_edit(s, n, 1, 10, 0, 4));
  assert(s[1].status == 254);
  assert(s[1].hour == 10);
  s[1].status = 255;

  // toggle : 255 -> 1 -> 255
  plan_toggle(s, n, 0);
  assert(s[0].status == 1);
  plan_toggle(s, n, 0);
  assert(s[0].status == 255);

  // Reset de minuit : tous les statuts repartent à venir, y compris un échec
  // (1). Sinon le créneau ne se relance plus jamais, slot_due exigeant 255.
  s[0].status = 1;
  s[1].status = 0;
  plan_reset_status(s, n);
  assert(s[0].status == 255);
  assert(s[1].status == 255);

  assert(plan_remove(s, n, 0));
  assert(n == 1 && s[0].id == 1);
  assert(!plan_remove(s, n, 0));

  // saturation : 10 entrées max
  Slot u[MAX_SLOTS];
  int k = 0;
  for (int i = 0; i < MAX_SLOTS; ++i) assert(plan_add(u, k, i, 0, 1));
  assert(!plan_add(u, k, 23, 0, 1));
  assert(k == MAX_SLOTS);
  // Un créneau créé dans le passé est ignoré jusqu'au lendemain (statut 1),
  // sinon la fenêtre de report le ferait tirer immédiatement.
  Slot p2[MAX_SLOTS];
  int q = 0;
  assert(plan_add(p2, q, 5, 0, 2, 8 * 60));    // passé
  assert(p2[0].status == 2);                   // ignoré, pas échec
  assert(plan_add(p2, q, 12, 0, 2, 8 * 60));   // futur
  assert(p2[1].status == 255);
  assert(plan_edit(p2, q, p2[1].id, 6, 0, 2, 8 * 60));   // déplacé dans le passé
  assert(p2[1].status == 2);

  printf("add/edit/remove/toggle: ok\n");
}

static void test_journal(void) {
  FeedEvent ev[MAX_EVENTS] = {};
  const uint32_t t0 = 1700000000;
  const uint32_t H = 3600;

  // Fenetre vide
  assert(journal_sum(ev, MAX_EVENTS, t0, false) == 0);
  assert(journal_next_drop(ev, MAX_EVENTS, t0) == 0);

  // Deux distributions auto, une manuelle, toutes en moins de 3 h
  assert(journal_push(ev, MAX_EVENTS, t0 - 9000, 2, false) >= 0);
  assert(journal_push(ev, MAX_EVENTS, t0 - 5000, 1, false) >= 0);
  assert(journal_push(ev, MAX_EVENTS, t0 - 500, 1, true) >= 0);
  assert(journal_sum(ev, MAX_EVENTS, t0, false) == 3);
  assert(journal_sum(ev, MAX_EVENTS, t0, true) == 1);

  // Precision a la seconde : une entree de t0-9000 n'est plus comptee a
  // t0-9000+86400, et elle l'est encore une seconde avant.
  assert(journal_sum(ev, MAX_EVENTS, t0 - 9000 + 86399, false) == 3);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 9000 + 86400, false) == 1);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 5000 + 86399, false) == 1);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 5000 + 86400, false) == 0);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 500 + 86399, true) == 1);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 500 + 86400, true) == 0);

  // Le cumul decroit sans qu'aucune distribution n'ait eu lieu
  assert(journal_sum(ev, MAX_EVENTS, t0 + 40 * H, false) == 0);

  // A la minute pres : un evenement a 10 h 05 sort a 10 h 05, pas a 10 h 00
  {
    FeedEvent j[MAX_EVENTS] = {};
    uint32_t t = 1700000000;              // peu importe l heure reelle
    journal_push(j, MAX_EVENTS, t - 300, 1, false);   // il y a 5 min
    assert(journal_sum(j, MAX_EVENTS, t - 300 + 86399, false) == 1);
    assert(journal_sum(j, MAX_EVENTS, t - 300 + 86400, false) == 0);
  }

  // Instant de la prochaine baisse, a la seconde
  {
    FeedEvent j[MAX_EVENTS] = {};
    journal_push(j, MAX_EVENTS, t0 - 5000, 1, false);
    journal_push(j, MAX_EVENTS, t0 - 500, 1, false);
    assert(journal_next_drop(j, MAX_EVENTS, t0) == t0 - 5000 + 86400);
    uint32_t after = t0 - 5000 + 86400;
    assert(journal_next_drop(j, MAX_EVENTS, after) == t0 - 500 + 86400);
  }

  // Aller-retour des totaux horaires : c'est ce qui survit au reboot
  {
    FeedEvent a[MAX_EVENTS] = {};
    journal_push(a, MAX_EVENTS, t0 - 7200, 2, false);
    journal_push(a, MAX_EVENTS, t0 - 60, 1, true);
    std::string buf;
    bucket_pack(a, MAX_EVENTS, t0, buf);
    assert(((uint8_t)buf[0] & 0x80) != 0);
    assert(buf.size() <= BUCKET_MAX_LEN);
    FeedEvent b[MAX_EVENTS] = {};
    int n = bucket_unpack((const uint8_t *)buf.data(), buf.size(), t0, b,
                          MAX_EVENTS);
    assert(n >= 2);
    assert(journal_sum(b, MAX_EVENTS, t0, false) == 2);
    assert(journal_sum(b, MAX_EVENTS, t0, true) == 1);
  }

  // Une meme heure sur deux jours reste distincte apres restauration
  {
    const uint32_t day0 = (t0 / 86400u) * 86400u;
    FeedEvent a[MAX_EVENTS] = {};
    journal_push(a, MAX_EVENTS, day0 - 3600, 5, false);  // hier
    journal_push(a, MAX_EVENTS, day0 + 60, 2, false);    // aujourd'hui
    std::string buf;
    bucket_pack(a, MAX_EVENTS, t0, buf);
    FeedEvent b[MAX_EVENTS] = {};
    assert(bucket_unpack((const uint8_t *)buf.data(), buf.size(), t0, b,
                         MAX_EVENTS) >= 2);
    int auj = 0, veille = 0;
    for (int i = 0; i < MAX_EVENTS; ++i) {
      if (b[i].ts == 0) continue;
      if (b[i].ts >= day0)
        auj += b[i].portions;
      else
        veille += b[i].portions;
    }
    assert(auj == 2);
    assert(veille == 5);
  }

  // Un total horaire superieur a 9 est fractionne, la somme reste juste
  {
    FeedEvent a[MAX_EVENTS] = {};
    for (int k = 0; k < 7; ++k)
      journal_push(a, MAX_EVENTS, t0 - 100 + (uint32_t)k, 9, false);
    std::string buf;
    bucket_pack(a, MAX_EVENTS, t0, buf);
    assert(buf.size() <= BUCKET_MAX_LEN);
    FeedEvent b[MAX_EVENTS] = {};
    int n = bucket_unpack((const uint8_t *)buf.data(), buf.size(), t0, b,
                          MAX_EVENTS);
    assert(n >= 1);
    assert(journal_sum(b, MAX_EVENTS, t0, false) == 63);
  }

  // Ancien format texte : relu tel quel au premier boot apres migration, et
  // une chaine corrompue s'arrete proprement sans rien inventer.
  {
    FeedEvent j[MAX_EVENTS] = {};
    const char *old = "1700000000;60:2:0;bad";
    assert(journal_parse((const uint8_t *)old, strlen(old), j, MAX_EVENTS, t0) == 1);
    assert(journal_parse(nullptr, 0, j, MAX_EVENTS, t0) == 0);
    const char *zero = "0;0:1:0";
    assert(journal_parse((const uint8_t *)zero, strlen(zero), j, MAX_EVENTS, t0) == 0);
  }

  // Recalcul du journalier depuis le journal : ce que fait le firmware au
  // demarrage et a minuit. Le 24 h et le journalier doivent sortir de la
  // meme table, sinon ils divergent apres un reboot.
  {
    FeedEvent e[MAX_EVENTS] = {};
    const uint32_t midnight = t0 - (t0 % 86400);
    journal_push(e, MAX_EVENTS, midnight + 60, 2, false);
    journal_push(e, MAX_EVENTS, midnight + 7200, 1, true);
    journal_push(e, MAX_EVENTS, midnight - 60, 5, false);  // la veille
    journal_push(e, MAX_EVENTS, midnight + 8000, 3, false);
    int a = 0, m = 0;
    journal_today(e, MAX_EVENTS, midnight, a, m);
    assert(a == 5);
    assert(m == 1);
  }

  // Saturation : la plus ancienne est ecrasee et l'appelant est averti
  {
    FeedEvent j[MAX_EVENTS] = {};
    for (int i = 0; i < MAX_EVENTS; ++i)
      assert(journal_push(j, MAX_EVENTS, t0 - 1000 + (uint32_t)i, 1, false) >= 0);
    assert(journal_push(j, MAX_EVENTS, t0, 1, false) == -1);
    assert(journal_sum(j, MAX_EVENTS, t0, false) == MAX_EVENTS);
  }

  printf("journal: ok\n");
}

static void test_decide(void) {
  const int64_t now = 1700000000;

  assert(decide(true, 25, 2, now, 0, 30) == Verdict::OK);
  assert(decide(false, 25, 2, now, 0, 30) == Verdict::DISABLED);
  assert(decide(true, 25, 0, now, 0, 30) == Verdict::BAD_AMOUNT);
  assert(decide(true, 25, 31, now, 0, 30) == Verdict::BAD_AMOUNT);
  assert(decide(true, 1, 2, now, 0, 30) == Verdict::NO_TOKENS);
  assert(decide(true, 2, 2, now, 0, 30) == Verdict::OK);

  // anti-glouton : refus 29 min après, acceptation à 30 min
  assert(decide(true, 25, 2, now + 29 * 60, now, 30) == Verdict::TOO_SOON);
  assert(decide(true, 25, 2, now + 30 * 60, now, 30) == Verdict::OK);

  // horloge revenue en arrière : pas de cooldown infini
  assert(decide(true, 25, 2, now - 60, now, 30) == Verdict::OK);

  // le quota est consulté avant le cooldown ? non : cooldown d'abord, mais
  // les deux refus sont distincts et stables
  assert(decide(true, 0, 2, now + 10 * 60, now, 30) == Verdict::TOO_SOON);
  // les manuelles ne passent pas par decide(); un automatique, si
  assert(decide(true, 10, 2, 1000, 990, 30) == Verdict::TOO_SOON);
  assert(decide(true, 1, 2, 1000, 0, 30) == Verdict::NO_TOKENS);
  printf("decide: ok\n");
}

static void test_slot_due(void) {
  Slot s;
  s.id = 0; s.hour = 8; s.minute = 45; s.portions = 2; s.status = 255;

  assert(!slot_due(s, 8 * 60 + 44, 10));   // pas encore
  assert(slot_due(s, 8 * 60 + 45, 10));    // à l'heure
  assert(slot_due(s, 8 * 60 + 55, 10));    // dans la fenêtre de rattrapage
  assert(!slot_due(s, 8 * 60 + 56, 10));   // au-delà : sauté
  // report d'une heure : un créneau bloqué par le quota reste dû
  assert(slot_due(s, 8 * 60 + 45, 60));    // à l'heure
  assert(slot_due(s, 9 * 60 + 44, 60));    // reporté, encore dans la fenêtre
  assert(!slot_due(s, 9 * 60 + 46, 60));   // report expiré

  s.status = 0;
  assert(!slot_due(s, 8 * 60 + 45, 10));   // déjà distribué

  s.status = 254;
  assert(!slot_due(s, 8 * 60 + 45, 10));   // en cours

  Slot e;  // hour 255 = vide
  assert(!slot_due(e, 8 * 60 + 45, 10));
  printf("slot_due: ok\n");
}


static void test_next_slot(void) {
  Slot s[3];
  int n = 0;
  plan_add(s, n, 8, 45, 2);
  plan_add(s, n, 14, 45, 2);
  plan_add(s, n, 20, 45, 2);
  assert(n == 3);

  assert(minutes_before_next_slot(s, n, 8 * 60) == 45);      // 8h00 -> 8h45
  assert(minutes_before_next_slot(s, n, 8 * 60 + 20) == 25);  // 8h20 -> 8h45
  assert(minutes_before_next_slot(s, n, 8 * 60 + 45) == 0);   // pile dessus
  assert(minutes_before_next_slot(s, n, 8 * 60 + 50) == 355); // apres -> 14h45
  assert(minutes_before_next_slot(s, n, 21 * 60) == 705);     // 21h00 -> 8h45 lendemain

  // Un creneau deja traite ou suspendu ne compte plus.
  s[1].status = 0;
  assert(minutes_before_next_slot(s, n, 9 * 60) == 705);      // 14h45 ignore -> 20h45
  s[1].status = 255;

  Slot vide[1];
  assert(minutes_before_next_slot(vide, 0, 600) == -1);
  printf("minutes_before_next_slot: ok\n");
}

static void test_decide_slot_soon(void) {
  const int64_t now = 1000000;
  // aucun historique, quota plein
  assert(decide(true, 25, 1, now, 0, 30, -1) == Verdict::OK);      // regle ignoree
  assert(decide(true, 25, 1, now, 0, 30, 45) == Verdict::OK);      // creneau loin
  assert(decide(true, 25, 1, now, 0, 30, 31) == Verdict::OK);      // juste au-dessus
  assert(decide(true, 25, 1, now, 0, 30, 30) == Verdict::SLOT_SOON); // a la limite
  assert(decide(true, 25, 1, now, 0, 30, 5) == Verdict::SLOT_SOON);
  assert(decide(true, 25, 1, now, 0, 30, 0) == Verdict::SLOT_SOON);

  // le cooldown passe avant la regle du creneau
  assert(decide(true, 25, 1, now, now - 60, 30, 5) == Verdict::TOO_SOON);
  // le quota passe apres la regle du creneau
  assert(decide(true, 0, 1, now, 0, 30, 45) == Verdict::NO_TOKENS);
  printf("decide/slot_soon: ok\n");
}

int main(void) {
  test_parse();
  test_edit();
  test_journal();
  test_decide();
  test_slot_due();
  test_next_slot();
  test_decide_slot_soon();
  printf("TOUT OK\n");
  return 0;
}
