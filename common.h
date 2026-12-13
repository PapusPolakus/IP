/*
 * System automatycznego podlewania – wspólne definicje.
 *
 * Każde urządzenie (administrator, centrala, czujnik, zraszacz) to osobny
 * proces uruchamiany w osobnej konsoli. Komunikacja odbywa się wyłącznie
 * przez jeden segment pamięci współdzielonej POSIX (shm_open + mmap).
 *
 * Synchronizacja:
 *   - mutex      : pthread_mutex_t (PTHREAD_PROCESS_SHARED + ROBUST) chroni
 *                  wszystkie pola segmentu przed wyścigiem (data race),
 *   - semafory   : nienazwane sem_t (pshared = 1) w segmencie – sygnalizacja
 *                  "w skrzynce jest nowa wiadomość" (bez aktywnego czekania),
 *   - numery sekwencyjne pozwalają odrzucać spóźnione / zdublowane odpowiedzi.
 */
#ifndef PODLEWANIE_COMMON_H
#define PODLEWANIE_COMMON_H

#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define SHM_NAME      "/podlewanie_shm"
#define SEM_INIT_NAME "/podlewanie_init"
#define SHM_MAGIC     0x504F444CU

/* Domyślna konfiguracja (administrator może ją zmienić w dowolnej chwili). */
#define DOMYSLNE_W_ZAD 50.0  /* [%]   */
#define DOMYSLNE_Y     5.0   /* [min] */

/*
 * Skala czasu: ile sekund rzeczywistych trwa jedna minuta systemowa.
 * Domyślnie 1 s (tryb demonstracyjny). Wartość można zmienić zmienną
 * środowiskową PODLEWANIE_SEK_NA_MIN (np. 60 = czas rzeczywisty); jest ona
 * odczytywana tylko przez proces, który tworzy segment, i zapisywana w nim,
 * dzięki czemu wszystkie procesy używają tej samej skali.
 */
#define DOMYSLNE_SEK_NA_MIN 1.0

/* Model gleby (symulacja środowiska fizycznego, nie protokół komunikacji). */
#define GLEBA_START      30.0 /* [%]       */
#define GLEBA_WZROST      6.0 /* [%/min]   przyrost przy włączonym zraszaczu */
#define GLEBA_PAROWANIE   1.5 /* [%/min]   ciągły spadek wilgotności          */

/* Czasy pracy urządzeń i limity oczekiwania na odpowiedź (sekundy rzeczywiste). */
#define CZAS_POMIARU_S        1.5
#define TIMEOUT_CZUJNIK_S     5.0
#define TIMEOUT_ZRASZACZ_S    3.0
#define PROBY_POMIARU         3

enum { START_POMIAR = 1 };

typedef enum {
    C_W_SPOCZYNKU = 0,
    C_WYSYLANIE_POLECENIA_POMIARU,
    C_NASLUCHIWANIE,
    C_PRZETWARZANIE_DANYCH,
    C_WYSYLANIE_POLECENIA_PODLEWANIA,
    C_PODLEWANIE_AKTYWNE
} stan_centrali_t;

typedef enum {
    S_W_SPOCZYNKU = 0,
    S_POMIAR_W_TOKU,
    S_TRANSMISJA_DANYCH
} stan_czujnika_t;

typedef struct {
    uint32_t        magic;
    pthread_mutex_t mutex;
    double          sek_na_min;
    int             zamknij;              /* 1 = administrator zamyka system */

    /* Administrator -> Centrala */
    double   W_zad;                       /* [0, 100] %  */
    double   Y;                           /* > 0 min     */
    unsigned wersja_konfiguracji;
    sem_t    sem_konfiguracja;            /* budzi centralę czekającą Y      */

    /* Centrala -> Czujnik */
    int      polecenie_pomiaru;           /* START_POMIAR                    */
    unsigned nr_pomiaru;
    sem_t    sem_pomiar;

    /* Czujnik -> Centrala */
    double   W;                           /* [0, 100] %  */
    unsigned nr_odpowiedzi;               /* = nr_pomiaru, którego dotyczy   */
    sem_t    sem_wynik;

    /* Centrala -> Zraszacz */
    int      polecenie_podlewania;        /* 0 / 1                           */
    unsigned nr_polecenia_podlewania;
    sem_t    sem_podlewanie;

    /* Zraszacz -> Centrala */
    int      status_zraszacza;            /* 0 / 1                           */
    unsigned nr_potwierdzenia;            /* = nr_polecenia_podlewania       */
    sem_t    sem_status;

    /* Podgląd stanu (tylko do odczytu dla administratora) */
    int      stan_centrali;
    int      stan_czujnika;
    double   ostatnie_X;                  /* [min] */
    pid_t    pid_centrala, pid_czujnik, pid_zraszacz;

    /* Symulacja gleby – aktualizowana leniwie na podstawie upływu czasu */
    double          gleba_W;
    struct timespec gleba_t;
    int             gleba_zraszanie;
} shm_t;

extern volatile sig_atomic_t przerwano;   /* ustawiane przez SIGINT/SIGTERM */

shm_t *shm_podlacz(const char *kto);
void   shm_odlacz(shm_t *s);
void   shm_usun_zasoby(void);

void shm_zablokuj(shm_t *s);
void shm_odblokuj(shm_t *s);

/* 0 = semafor opuszczony, ETIMEDOUT = minął czas, EINTR = przerwano sygnałem */
int  sem_czekaj(sem_t *sem, double timeout_s);
void sem_podnies(sem_t *sem);

void   zainstaluj_obsluge_sygnalow(void);
int    zarejestruj_proces(shm_t *s, pid_t *pole, const char *kto);
void   spij(double sekundy);
double teraz_s(void);

void log_msg(const char *kto, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

const char *nazwa_stanu_centrali(int stan);
const char *nazwa_stanu_czujnika(int stan);

/* Wywoływać z zablokowanym muteksem. */
double gleba_aktualizuj(shm_t *s);
void   gleba_ustaw_zraszanie(shm_t *s, int wlaczone);

#endif
