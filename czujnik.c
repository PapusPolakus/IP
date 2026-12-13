/*
 * Czujnik wilgotności gleby.
 *
 *   w_spoczynku -> pomiar_w_toku       : odebrano polecenie_pomiaru
 *   pomiar_w_toku -> transmisja_danych : pomiar zakończony, wyznaczono W
 *   transmisja_danych -> w_spoczynku   : wysłano W do centrali
 */
#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char *KTO = "CZUJNIK";
static shm_t *s;
static int stan = S_W_SPOCZYNKU;

static void zmien_stan(int nowy, const char *powod)
{
    shm_zablokuj(s);
    s->stan_czujnika = nowy;
    shm_odblokuj(s);
    log_msg(KTO, "%s -> %s : %s", nazwa_stanu_czujnika(stan),
            nazwa_stanu_czujnika(nowy), powod);
    stan = nowy;
}

int main(void)
{
    zainstaluj_obsluge_sygnalow();
    srand((unsigned)getpid() ^ (unsigned)time(NULL));
    s = shm_podlacz(KTO);
    if (!zarejestruj_proces(s, &s->pid_czujnik, KTO))
        return EXIT_FAILURE;

    log_msg(KTO, "stan początkowy: %s", nazwa_stanu_czujnika(stan));
    char opis[128];

    while (!przerwano) {
        int r = sem_czekaj(&s->sem_pomiar, -1);
        if (r == EINTR)
            continue;

        shm_zablokuj(s);
        int zamknij = s->zamknij;
        int polecenie = s->polecenie_pomiaru;
        unsigned nr = s->nr_pomiaru;
        s->polecenie_pomiaru = 0;
        shm_odblokuj(s);

        if (zamknij)
            break;
        if (polecenie != START_POMIAR)
            continue;

        snprintf(opis, sizeof(opis), "odebrano polecenie_pomiaru START_POMIAR (nr %u)", nr);
        zmien_stan(S_POMIAR_W_TOKU, opis);

        spij(CZAS_POMIARU_S);
        if (przerwano)
            break;

        shm_zablokuj(s);
        double W = gleba_aktualizuj(s);
        shm_odblokuj(s);
        W += ((double)rand() / RAND_MAX - 0.5);  /* szum pomiarowy ±0.5% */
        if (W < 0.0)   W = 0.0;
        if (W > 100.0) W = 100.0;

        snprintf(opis, sizeof(opis), "pomiar zakończony, W = %.1f%%", W);
        zmien_stan(S_TRANSMISJA_DANYCH, opis);

        shm_zablokuj(s);
        s->W = W;
        s->nr_odpowiedzi = nr;
        shm_odblokuj(s);
        sem_podnies(&s->sem_wynik);

        snprintf(opis, sizeof(opis), "wysłano W = %.1f%% do centrali (nr %u)", W, nr);
        zmien_stan(S_W_SPOCZYNKU, opis);
    }

    log_msg(KTO, "zamykanie...");
    shm_zablokuj(s);
    s->stan_czujnika = S_W_SPOCZYNKU;
    s->pid_czujnik = 0;
    shm_odblokuj(s);
    shm_odlacz(s);
    return EXIT_SUCCESS;
}
