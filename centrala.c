/*
 * Centralna jednostka sterująca.
 *
 * Automat stanów:
 *   w_spoczynku -> wysylanie_polecenia_pomiaru       : start systemu / upłynął Y
 *   wysylanie_polecenia_pomiaru -> nasluchiwanie      : wysłano polecenie_pomiaru
 *   nasluchiwanie -> przetwarzanie_danych             : odebrano W
 *   przetwarzanie_danych -> wysylanie_polecenia_podl. : W <  W_zad (X, polecenie = 1)
 *   przetwarzanie_danych -> w_spoczynku               : W >= W_zad
 *   wysylanie_polecenia_podl. -> podlewanie_aktywne   : wysłano polecenie = 1
 *   podlewanie_aktywne -> wysylanie_polecenia_podl.   : upłynął X (polecenie = 0)
 *   wysylanie_polecenia_podl. -> w_spoczynku          : wysłano polecenie = 0
 */
#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static const char *KTO = "CENTRALA";
static shm_t *s;
static int stan = C_W_SPOCZYNKU;

static void zmien_stan(int nowy, const char *powod)
{
    shm_zablokuj(s);
    s->stan_centrali = nowy;
    shm_odblokuj(s);
    log_msg(KTO, "%s -> %s : %s", nazwa_stanu_centrali(stan),
            nazwa_stanu_centrali(nowy), powod);
    stan = nowy;
}

static int zamykanie(void)
{
    if (przerwano)
        return 1;
    shm_zablokuj(s);
    int z = s->zamknij;
    shm_odblokuj(s);
    return z;
}

/* Czeka do chwili start + Y (Y czytane na bieżąco, więc zmiana Y przez
 * administratora działa natychmiast). Zwraca 1 gdy czas minął, 0 przy zamykaniu. */
static int czekaj_Y(void)
{
    double start = teraz_s();
    shm_zablokuj(s);
    double Y = s->Y;
    shm_odblokuj(s);
    log_msg(KTO, "oczekiwanie Y = %.2f min do kolejnego pomiaru", Y);

    for (;;) {
        if (zamykanie())
            return 0;
        shm_zablokuj(s);
        double Y_teraz = s->Y;
        shm_odblokuj(s);
        if (Y_teraz != Y) {
            log_msg(KTO, "administrator zmienił Y: %.2f -> %.2f min", Y, Y_teraz);
            Y = Y_teraz;
        }
        double pozostalo = start + Y * s->sek_na_min - teraz_s();
        if (pozostalo <= 0)
            return 1;
        sem_czekaj(&s->sem_konfiguracja, pozostalo);
    }
}

/* Odlicza czas X. Zwraca 1 gdy czas minął, 0 przy zamykaniu. */
static int czekaj_X(double X_min)
{
    double koniec = teraz_s() + X_min * s->sek_na_min;
    for (;;) {
        if (zamykanie())
            return 0;
        double pozostalo = koniec - teraz_s();
        if (pozostalo <= 0)
            return 1;
        sem_czekaj(&s->sem_konfiguracja, pozostalo);
    }
}

/* Zwraca 1 i ustawia *W po odebraniu odpowiedzi na pomiar nr; 0 po przekroczeniu czasu. */
static int odbierz_wynik(unsigned nr, double *W)
{
    double koniec = teraz_s() + TIMEOUT_CZUJNIK_S;
    for (;;) {
        if (zamykanie())
            return 0;
        double pozostalo = koniec - teraz_s();
        if (pozostalo <= 0)
            return 0;
        int r = sem_czekaj(&s->sem_wynik, pozostalo);
        if (r == ETIMEDOUT)
            return 0;
        if (r != 0)
            continue;

        shm_zablokuj(s);
        unsigned nr_odp = s->nr_odpowiedzi;
        double w = s->W;
        shm_odblokuj(s);

        if (nr_odp == nr) {
            *W = w;
            return 1;
        }
        log_msg(KTO, "odrzucono spóźnioną odpowiedź czujnika (nr %u, oczekiwano %u)",
                nr_odp, nr);
    }
}

/* Wysyła polecenie_podlewania i czeka na status_zraszacza. Zwraca 1 po potwierdzeniu. */
static int wyslij_polecenie_podlewania(int wartosc)
{
    shm_zablokuj(s);
    s->polecenie_podlewania = wartosc;
    unsigned nr = ++s->nr_polecenia_podlewania;
    shm_odblokuj(s);
    sem_podnies(&s->sem_podlewanie);
    log_msg(KTO, "polecenie_podlewania = %d (nr %u) -> zraszacz", wartosc, nr);

    double koniec = teraz_s() + TIMEOUT_ZRASZACZ_S;
    for (;;) {
        double pozostalo = koniec - teraz_s();
        if (pozostalo <= 0)
            break;
        int r = sem_czekaj(&s->sem_status, pozostalo);
        if (r == ETIMEDOUT)
            break;
        if (r != 0)
            continue;

        shm_zablokuj(s);
        unsigned nr_potw = s->nr_potwierdzenia;
        int status = s->status_zraszacza;
        int zamknij = s->zamknij;
        shm_odblokuj(s);

        if (nr_potw == nr && status == wartosc) {
            log_msg(KTO, "zraszacz potwierdził status_zraszacza = %d", status);
            return 1;
        }
        if (zamknij)
            return 0;
    }
    log_msg(KTO, "UWAGA: brak potwierdzenia od zraszacza (czy proces działa?)");
    return 0;
}

int main(void)
{
    zainstaluj_obsluge_sygnalow();
    s = shm_podlacz(KTO);
    if (!zarejestruj_proces(s, &s->pid_centrala, KTO))
        return EXIT_FAILURE;

    int pierwszy_cykl = 1;
    int proby = 0;
    unsigned nr_pomiaru = 0;
    double W = 0.0, X_min = 0.0;
    int polecenie = 0;
    char opis[160];

    log_msg(KTO, "stan początkowy: %s", nazwa_stanu_centrali(stan));

    /* Poprzednia centrala mogła zginąć (np. kill -9) w trakcie podlewania. */
    shm_zablokuj(s);
    int zraszacz_wlaczony_na_starcie = s->status_zraszacza;
    shm_odblokuj(s);
    if (zraszacz_wlaczony_na_starcie) {
        log_msg(KTO, "zraszacz jest włączony po poprzedniej sesji – wyłączanie");
        wyslij_polecenie_podlewania(0);
    }

    while (!zamykanie()) {
        switch (stan) {
        case C_W_SPOCZYNKU:
            if (pierwszy_cykl) {
                pierwszy_cykl = 0;
                zmien_stan(C_WYSYLANIE_POLECENIA_POMIARU, "uruchomienie systemu");
            } else if (czekaj_Y()) {
                zmien_stan(C_WYSYLANIE_POLECENIA_POMIARU, "upłynął czas Y");
            }
            break;

        case C_WYSYLANIE_POLECENIA_POMIARU:
            shm_zablokuj(s);
            s->polecenie_pomiaru = START_POMIAR;
            nr_pomiaru = ++s->nr_pomiaru;
            shm_odblokuj(s);
            sem_podnies(&s->sem_pomiar);
            snprintf(opis, sizeof(opis), "wysłano polecenie_pomiaru START_POMIAR (nr %u)",
                     nr_pomiaru);
            zmien_stan(C_NASLUCHIWANIE, opis);
            break;

        case C_NASLUCHIWANIE:
            if (odbierz_wynik(nr_pomiaru, &W)) {
                proby = 0;
                snprintf(opis, sizeof(opis), "odebrano wartość W = %.1f%% od czujnika", W);
                zmien_stan(C_PRZETWARZANIE_DANYCH, opis);
            } else if (!zamykanie()) {
                if (++proby < PROBY_POMIARU) {
                    snprintf(opis, sizeof(opis),
                             "brak odpowiedzi czujnika – ponowienie (%d/%d)",
                             proby + 1, PROBY_POMIARU);
                    zmien_stan(C_WYSYLANIE_POLECENIA_POMIARU, opis);
                } else {
                    proby = 0;
                    zmien_stan(C_W_SPOCZYNKU, "czujnik nie odpowiada – cykl pominięty");
                }
            }
            break;

        case C_PRZETWARZANIE_DANYCH: {
            shm_zablokuj(s);
            double W_zad = s->W_zad;
            shm_odblokuj(s);

            if (W < W_zad) {
                X_min = (W_zad - W) / (GLEBA_WZROST - GLEBA_PAROWANIE);
                shm_zablokuj(s);
                s->ostatnie_X = X_min;
                shm_odblokuj(s);
                polecenie = 1;
                snprintf(opis, sizeof(opis),
                         "W = %.1f%% < W_zad = %.1f%%, X = %.2f min, polecenie_podlewania = 1",
                         W, W_zad, X_min);
                zmien_stan(C_WYSYLANIE_POLECENIA_PODLEWANIA, opis);
            } else {
                snprintf(opis, sizeof(opis),
                         "W = %.1f%% >= W_zad = %.1f%% – zraszacz pozostaje wyłączony",
                         W, W_zad);
                zmien_stan(C_W_SPOCZYNKU, opis);
            }
            break;
        }

        case C_WYSYLANIE_POLECENIA_PODLEWANIA:
            if (polecenie == 1) {
                if (wyslij_polecenie_podlewania(1)) {
                    snprintf(opis, sizeof(opis),
                             "wysłano polecenie_podlewania = 1, start odliczania X = %.2f min",
                             X_min);
                    zmien_stan(C_PODLEWANIE_AKTYWNE, opis);
                } else {
                    wyslij_polecenie_podlewania(0);
                    zmien_stan(C_W_SPOCZYNKU, "zraszacz nie potwierdził włączenia – cykl przerwany");
                }
            } else {
                wyslij_polecenie_podlewania(0);
                zmien_stan(C_W_SPOCZYNKU, "wysłano polecenie_podlewania = 0");
            }
            break;

        case C_PODLEWANIE_AKTYWNE:
            if (czekaj_X(X_min)) {
                polecenie = 0;
                zmien_stan(C_WYSYLANIE_POLECENIA_PODLEWANIA,
                           "upłynął czas X, polecenie_podlewania = 0");
            }
            break;
        }
    }

    log_msg(KTO, "zamykanie...");
    shm_zablokuj(s);
    int zraszacz_wlaczony = s->status_zraszacza;
    int system_zamykany = s->zamknij;
    shm_odblokuj(s);
    /* Bezpieczne zatrzymanie: nie zostawiamy włączonego zraszacza. */
    if (zraszacz_wlaczony && !system_zamykany)
        wyslij_polecenie_podlewania(0);

    shm_zablokuj(s);
    s->stan_centrali = C_W_SPOCZYNKU;
    s->pid_centrala = 0;
    shm_odblokuj(s);
    shm_odlacz(s);
    return EXIT_SUCCESS;
}
