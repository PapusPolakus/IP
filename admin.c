/*
 * Konsola administratora: konfiguracja W_zad i Y, podgląd stanu systemu,
 * zamknięcie systemu.
 *
 * Użycie:
 *   ./admin          – menu interaktywne
 *   ./admin --reset  – usunięcie pozostałości IPC po awarii (shm + semafor)
 */
#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *KTO = "ADMIN";
static shm_t *s;

/* Wczytuje całą linię; zbyt długą linię odrzuca w całości (zwraca 0), przy EOF zwraca -1. */
static int wczytaj_linie(char *bufor, size_t rozmiar)
{
    if (!fgets(bufor, (int)rozmiar, stdin))
        return -1;
    if (strchr(bufor, '\n') == NULL && !feof(stdin)) {
        int c;
        while ((c = getchar()) != '\n' && c != EOF)
            ;
        return 0;
    }
    return 1;
}

static int wczytaj_liczbe(const char *zacheta, double *wynik)
{
    char linia[128];
    printf("%s", zacheta);
    fflush(stdout);
    int r = wczytaj_linie(linia, sizeof(linia));
    if (r <= 0)
        return r;
    char *przecinek = strchr(linia, ',');
    if (przecinek)
        *przecinek = '.';
    char *koniec;
    errno = 0;
    double v = strtod(linia, &koniec);
    if (koniec == linia || errno != 0 || !isfinite(v))
        return 0;
    while (*koniec == ' ' || *koniec == '\t' || *koniec == '\n' || *koniec == '\r')
        koniec++;
    if (*koniec != '\0')
        return 0;
    *wynik = v;
    return 1;
}

static void powiadom_centrale(void)
{
    sem_podnies(&s->sem_konfiguracja);
}

static void ustaw_W_zad(void)
{
    double v;
    int r = wczytaj_liczbe("Podaj W_zad [0..100 %]: ", &v);
    if (r < 0)
        return;
    if (r == 0 || v < 0.0 || v > 100.0) {
        printf("Błąd: W_zad musi być liczbą z przedziału [0, 100].\n");
        return;
    }
    shm_zablokuj(s);
    s->W_zad = v;
    s->wersja_konfiguracji++;
    shm_odblokuj(s);
    powiadom_centrale();
    log_msg(KTO, "ustawiono wartosc_W_zad = %.1f%% (obowiązuje od najbliższego porównania)", v);
}

static void ustaw_Y(void)
{
    double v;
    int r = wczytaj_liczbe("Podaj interwał Y [> 0 min]: ", &v);
    if (r < 0)
        return;
    if (r == 0 || v <= 0.0) {
        printf("Błąd: Y musi być liczbą większą od 0.\n");
        return;
    }
    shm_zablokuj(s);
    s->Y = v;
    s->wersja_konfiguracji++;
    shm_odblokuj(s);
    powiadom_centrale();
    log_msg(KTO, "ustawiono interwal_Y = %.2f min", v);
}

static const char *aktywny(pid_t pid)
{
    return (pid != 0 && kill(pid, 0) == 0) ? "działa" : "nie działa";
}

static void pokaz_stan(void)
{
    shm_zablokuj(s);
    shm_t k = *s;          /* spójna migawka wykonana pod muteksem */
    double gleba = gleba_aktualizuj(s);
    shm_odblokuj(s);

    printf("\n------------------- STAN SYSTEMU -------------------\n");
    printf(" Konfiguracja : W_zad = %.1f %%, Y = %.2f min (wersja %u)\n",
           k.W_zad, k.Y, k.wersja_konfiguracji);
    printf(" Centrala     : %-10s stan = %s\n", aktywny(k.pid_centrala),
           nazwa_stanu_centrali(k.stan_centrali));
    printf(" Czujnik      : %-10s stan = %s\n", aktywny(k.pid_czujnik),
           nazwa_stanu_czujnika(k.stan_czujnika));
    printf(" Zraszacz     : %-10s status_zraszacza = %d\n", aktywny(k.pid_zraszacz),
           k.status_zraszacza);
    if (k.W >= 0)
        printf(" Ostatni W    : %.1f %% (pomiar nr %u)\n", k.W, k.nr_odpowiedzi);
    else
        printf(" Ostatni W    : brak pomiaru\n");
    printf(" Ostatnie X   : %.2f min\n", k.ostatnie_X);
    printf(" [symulacja]  : rzeczywista wilgotność gleby = %.1f %%\n", gleba);
    printf("----------------------------------------------------\n\n");
}

static void zamknij_system(void)
{
    shm_zablokuj(s);
    s->zamknij = 1;
    shm_odblokuj(s);

    /* Budzimy wszystkie procesy czekające na semaforach, aby zauważyły flagę. */
    for (int i = 0; i < 3; i++) {
        sem_podnies(&s->sem_konfiguracja);
        sem_podnies(&s->sem_pomiar);
        sem_podnies(&s->sem_wynik);
        sem_podnies(&s->sem_podlewanie);
        sem_podnies(&s->sem_status);
    }

    log_msg(KTO, "wysłano sygnał zamknięcia, oczekiwanie na zakończenie urządzeń...");
    for (int i = 0; i < 50; i++) {
        shm_zablokuj(s);
        int pozostale = (s->pid_centrala != 0) + (s->pid_czujnik != 0) +
                        (s->pid_zraszacz != 0);
        shm_odblokuj(s);
        if (pozostale == 0)
            break;
        spij(0.1);
    }
    shm_odlacz(s);
    shm_usun_zasoby();
    log_msg(KTO, "usunięto pamięć współdzieloną – system zamknięty");
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--reset") == 0) {
        shm_usun_zasoby();
        printf("Usunięto zasoby IPC (%s, %s).\n", SHM_NAME, SEM_INIT_NAME);
        return EXIT_SUCCESS;
    }

    s = shm_podlacz(KTO);

    for (;;) {
        printf("\n=== ADMINISTRATOR ===\n"
               " 1 - ustaw W_zad (wilgotność zadana)\n"
               " 2 - ustaw Y (odstęp między pomiarami)\n"
               " 3 - pokaż stan systemu\n"
               " 9 - zamknij cały system\n"
               " 0 - wyjdź z konsoli administratora\n"
               "Wybór: ");
        fflush(stdout);

        char linia[32];
        int r = wczytaj_linie(linia, sizeof(linia));
        if (r < 0)
            break;
        linia[strcspn(linia, " \t\r\n")] = '\0';
        if (r == 0 || strlen(linia) > 1) {
            printf("Nieznana opcja.\n");
            continue;
        }
        switch (linia[0]) {
        case '1': ustaw_W_zad(); break;
        case '2': ustaw_Y(); break;
        case '3': pokaz_stan(); break;
        case '9': zamknij_system(); return EXIT_SUCCESS;
        case '0': shm_odlacz(s); return EXIT_SUCCESS;
        case '\0': break;
        default: printf("Nieznana opcja.\n");
        }
    }
    shm_odlacz(s);
    return EXIT_SUCCESS;
}
