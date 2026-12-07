// Vérification exécutable de firmware/feeder_core.h — g++ -std=c++17 -O1
//   g++ -std=c++17 -I../firmware ../firmware/feeder_core.h test_core.cpp -o test_core && ./test_core
#include <cassert>
#include <cstdio>
#include <cstring>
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
  printf("add/edit/remove/toggle: ok\n");
}

static void test_journal(void) {
  FeedEvent ev[MAX_EVENTS] = {};
  const uint32_t t0 = 1700000000;

  // Fenêtre vide
  assert(journal_sum(ev, MAX_EVENTS, t0, false) == 0);

  // Deux distributions auto, une manuelle
  assert(journal_push(ev, MAX_EVENTS, t0 - 3600, 2, false) >= 0);
  assert(journal_push(ev, MAX_EVENTS, t0 - 1800, 1, false) >= 0);
  assert(journal_push(ev, MAX_EVENTS, t0 - 900, 1, true) >= 0);
  assert(journal_sum(ev, MAX_EVENTS, t0, false) == 3);
  assert(journal_sum(ev, MAX_EVENTS, t0, true) == 1);

  // À 23 h, tout est encore dans la fenêtre
  assert(journal_sum(ev, MAX_EVENTS, t0 + 22 * 3600, false) == 3);

  // À 24 h + 1 s, les entrées sortent une par une, à leur heure exacte
  assert(journal_sum(ev, MAX_EVENTS, t0 - 3600 + WINDOW_S + 1, false) == 1);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 1800 + WINDOW_S + 1, false) == 0);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 900 + WINDOW_S + 1, true) == 0);

  // Le cumul décroît sans qu'aucune distribution n'ait eu lieu : c'est
  // exactement ce qu'un seau à jetons ne savait pas faire.
  assert(journal_sum(ev, MAX_EVENTS, t0 - 100, false) == 3);
  assert(journal_sum(ev, MAX_EVENTS, t0 - 100 + WINDOW_S / 2, false) == 3);

  // Purge : la fenêtre vidée ne laisse plus rien à sommer
  journal_prune(ev, MAX_EVENTS, t0 + 2 * WINDOW_S);
  assert(journal_sum(ev, MAX_EVENTS, t0 + 2 * WINDOW_S, false) == 0);
  assert(journal_sum(ev, MAX_EVENTS, t0 + 2 * WINDOW_S, true) == 0);

  // Aller-retour texte : c'est ce qui survit au reboot
  FeedEvent ev2[MAX_EVENTS] = {};
  assert(journal_push(ev2, MAX_EVENTS, t0 - 7200, 2, false) >= 0);
  assert(journal_push(ev2, MAX_EVENTS, t0 - 60, 1, true) >= 0);
  char buf[JOURNAL_LEN];
  journal_format(ev2, MAX_EVENTS, buf, sizeof buf);
  FeedEvent ev3[MAX_EVENTS] = {};
  int n = journal_parse(buf, ev3, MAX_EVENTS);
  assert(n == 2);
  assert(journal_sum(ev3, MAX_EVENTS, t0, false) == 2);
  assert(journal_sum(ev3, MAX_EVENTS, t0, true) == 1);

  // Une chaîne corrompue s'arrête proprement, sans rien inventer
  FeedEvent ev4[MAX_EVENTS] = {};
  assert(journal_parse("1700000000:2:0;17000", ev4, MAX_EVENTS) == 1);
  assert(journal_sum(ev4, MAX_EVENTS, t0, false) == 2);
  assert(journal_parse("", ev4, MAX_EVENTS) == 0);
  assert(journal_parse(nullptr, ev4, MAX_EVENTS) == 0);

  // Saturation : la plus ancienne est écrasée et l'appelant est averti
  FeedEvent ev5[MAX_EVENTS] = {};
  for (int i = 0; i < MAX_EVENTS; ++i)
    assert(journal_push(ev5, MAX_EVENTS, t0 - 1000 + (uint32_t)i, 1, false) >= 0);
  assert(journal_push(ev5, MAX_EVENTS, t0, 1, false) == -1);
  assert(journal_sum(ev5, MAX_EVENTS, t0, false) == MAX_EVENTS);


  // Plus ancienne entrée de la fenêtre : c'est elle qui fixe l'instant de
  // la prochaine baisse.
  {
    FeedEvent j[MAX_EVENTS] = {};
    const uint32_t base = 1700000000;
    assert(journal_oldest(j, MAX_EVENTS, base, false) == 0);
    journal_push(j, MAX_EVENTS, base - 5000, 1, false);
    journal_push(j, MAX_EVENTS, base - 7200, 2, false);
    journal_push(j, MAX_EVENTS, base - 100, 1, true);
    assert(journal_oldest(j, MAX_EVENTS, base, false) == base - 7200);
    assert(journal_oldest(j, MAX_EVENTS, base, true) == base - 100);
    // Une fois la plus ancienne sortie, c'est la suivante qui commande
    assert(journal_oldest(j, MAX_EVENTS, base - 7200 + WINDOW_S + 1, false)
           == base - 5000);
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
  printf("decide: ok\n");
}

static void test_slot_due(void) {
  Slot s;
  s.id = 0; s.hour = 8; s.minute = 45; s.portions = 2; s.status = 255;

  assert(!slot_due(s, 8 * 60 + 44, 10));   // pas encore
  assert(slot_due(s, 8 * 60 + 45, 10));    // à l'heure
  assert(slot_due(s, 8 * 60 + 55, 10));    // dans la fenêtre de rattrapage
  assert(!slot_due(s, 8 * 60 + 56, 10));   // au-delà : sauté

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
