/*
 * Zraszacz.
 *
 *   0 -> 1 : odebrano polecenie_podlewania = 1
 *   1 -> 0 : odebrano polecenie_podlewania = 0
 *
 * Po każdym poleceniu zraszacz odsyła status_zraszacza (potwierdzenie).
 */
#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static const char *KTO = "ZRASZACZ";
static shm_t *s;

static void ustaw_status(int status, unsigned nr)
{
    shm_zablokuj(s);
    int poprzedni = s->status_zraszacza;
    gleba_ustaw_zraszanie(s, status);
    s->status_zraszacza = status;
    s->nr_potwierdzenia = nr;
    shm_odblokuj(s);
    sem_podnies(&s->sem_status);

    if (poprzedni != status)
        log_msg(KTO, "%d -> %d : odebrano polecenie_podlewania = %d (nr %u) – %s",
                poprzedni, status, status, nr, status ? "WŁĄCZONY" : "WYŁĄCZONY");
    else
        log_msg(KTO, "polecenie_podlewania = %d (nr %u) – stan bez zmian (%d)",
                status, nr, status);
}

int main(void)
{
    zainstaluj_obsluge_sygnalow();
    s = shm_podlacz(KTO);
    if (!zarejestruj_proces(s, &s->pid_zraszacz, KTO))
        return EXIT_FAILURE;

    shm_zablokuj(s);
    gleba_ustaw_zraszanie(s, 0);
    s->status_zraszacza = 0;
    shm_odblokuj(s);
    log_msg(KTO, "start procesu, status_zraszacza = 0 (wyłączony)");

    while (!przerwano) {
        int r = sem_czekaj(&s->sem_podlewanie, -1);
        if (r == EINTR)
            continue;

        shm_zablokuj(s);
        int zamknij = s->zamknij;
        int polecenie = s->polecenie_podlewania;
        unsigned nr = s->nr_polecenia_podlewania;
        shm_odblokuj(s);

        if (zamknij)
            break;
        ustaw_status(polecenie ? 1 : 0, nr);
    }

    log_msg(KTO, "zamykanie – wyłączanie zraszacza");
    shm_zablokuj(s);
    gleba_ustaw_zraszanie(s, 0);
    s->status_zraszacza = 0;
    s->pid_zraszacz = 0;
    shm_odblokuj(s);
    shm_odlacz(s);
    return EXIT_SUCCESS;
}
