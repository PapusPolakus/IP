#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

volatile sig_atomic_t przerwano = 0;

static void blad_krytyczny(const char *co)
{
    perror(co);
    exit(EXIT_FAILURE);
}

static void inicjalizuj_segment(shm_t *s)
{
    memset(s, 0, sizeof(*s));

    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    /* Jeśli proces zginie trzymając mutex, kolejny dostanie EOWNERDEAD
     * zamiast zakleszczyć się na zawsze. */
    pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
    if (pthread_mutex_init(&s->mutex, &attr) != 0)
        blad_krytyczny("pthread_mutex_init");
    pthread_mutexattr_destroy(&attr);

    if (sem_init(&s->sem_konfiguracja, 1, 0) == -1 ||
        sem_init(&s->sem_pomiar, 1, 0) == -1 ||
        sem_init(&s->sem_wynik, 1, 0) == -1 ||
        sem_init(&s->sem_podlewanie, 1, 0) == -1 ||
        sem_init(&s->sem_status, 1, 0) == -1)
        blad_krytyczny("sem_init");

    const char *env = getenv("PODLEWANIE_SEK_NA_MIN");
    double skala = env ? atof(env) : DOMYSLNE_SEK_NA_MIN;
    s->sek_na_min = (isfinite(skala) && skala > 0) ? skala : DOMYSLNE_SEK_NA_MIN;

    s->W_zad = DOMYSLNE_W_ZAD;
    s->Y = DOMYSLNE_Y;
    s->W = -1.0;
    s->stan_centrali = C_W_SPOCZYNKU;
    s->stan_czujnika = S_W_SPOCZYNKU;

    s->gleba_W = GLEBA_START;
    clock_gettime(CLOCK_MONOTONIC, &s->gleba_t);

    /* magic ustawiany na końcu – oznacza w pełni zainicjalizowany segment */
    s->magic = SHM_MAGIC;
}

shm_t *shm_podlacz(const char *kto)
{
    /* Nazwany semafor (wartość początkowa 1) serializuje tworzenie
     * i inicjalizację segmentu, gdy kilka procesów startuje jednocześnie. */
    sem_t *init = sem_open(SEM_INIT_NAME, O_CREAT, 0600, 1);
    if (init == SEM_FAILED)
        blad_krytyczny("sem_open(" SEM_INIT_NAME ")");
    while (sem_wait(init) == -1) {
        if (errno != EINTR)
            blad_krytyczny("sem_wait(init)");
    }

    int nowy = 0;
    int fd = shm_open(SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        nowy = 1;
        if (ftruncate(fd, sizeof(shm_t)) == -1)
            blad_krytyczny("ftruncate");
    } else if (errno == EEXIST) {
        fd = shm_open(SHM_NAME, O_RDWR, 0600);
    }
    if (fd < 0)
        blad_krytyczny("shm_open(" SHM_NAME ")");

    struct stat st;
    if (fstat(fd, &st) == -1)
        blad_krytyczny("fstat");
    if ((size_t)st.st_size < sizeof(shm_t)) {
        fprintf(stderr, "[%s] Segment %s ma zły rozmiar – uruchom ./admin --reset\n",
                kto, SHM_NAME);
        exit(EXIT_FAILURE);
    }

    shm_t *s = mmap(NULL, sizeof(shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (s == MAP_FAILED)
        blad_krytyczny("mmap");
    close(fd);

    if (nowy)
        inicjalizuj_segment(s);

    sem_post(init);
    sem_close(init);

    if (s->magic != SHM_MAGIC) {
        fprintf(stderr, "[%s] Segment %s jest uszkodzony – uruchom ./admin --reset\n",
                kto, SHM_NAME);
        exit(EXIT_FAILURE);
    }
    if (s->zamknij) {
        fprintf(stderr, "[%s] Segment pochodzi z zamkniętej sesji – uruchom ./admin --reset\n",
                kto);
        exit(EXIT_FAILURE);
    }

    log_msg(kto, "%s %s (1 min systemowa = %.2f s)",
            nowy ? "utworzono pamięć współdzieloną" : "podłączono do pamięci współdzielonej",
            SHM_NAME, s->sek_na_min);
    return s;
}

void shm_odlacz(shm_t *s)
{
    munmap(s, sizeof(shm_t));
}

void shm_usun_zasoby(void)
{
    shm_unlink(SHM_NAME);
    sem_unlink(SEM_INIT_NAME);
}

void shm_zablokuj(shm_t *s)
{
    int r = pthread_mutex_lock(&s->mutex);
    if (r == EOWNERDEAD) {
        fprintf(stderr, "[!] Proces trzymający mutex zakończył się nieoczekiwanie – "
                        "przywracanie spójności muteksu\n");
        pthread_mutex_consistent(&s->mutex);
    } else if (r != 0) {
        errno = r;
        blad_krytyczny("pthread_mutex_lock");
    }
}

void shm_odblokuj(shm_t *s)
{
    pthread_mutex_unlock(&s->mutex);
}

int sem_czekaj(sem_t *sem, double timeout_s)
{
    int r;
    if (timeout_s < 0) {
        r = sem_wait(sem);
    } else {
        /* Wywołujący czekają w pętli i przeliczają pozostały czas, więc
         * ograniczenie pojedynczego oczekiwania chroni tylko przed przepełnieniem. */
        if (timeout_s > 3600.0)
            timeout_s = 3600.0;
        struct timespec ts;
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
        /* zegar monotoniczny – odporny na zmiany czasu systemowego */
        clock_gettime(CLOCK_MONOTONIC, &ts);
#else
        clock_gettime(CLOCK_REALTIME, &ts);
#endif
        long long ns = ts.tv_nsec + (long long)(timeout_s * 1e9);
        ts.tv_sec += ns / 1000000000LL;
        ts.tv_nsec = ns % 1000000000LL;
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
        r = sem_clockwait(sem, CLOCK_MONOTONIC, &ts);
#else
        r = sem_timedwait(sem, &ts);
#endif
    }
    return r == 0 ? 0 : errno;
}

void sem_podnies(sem_t *sem)
{
    if (sem_post(sem) == -1)
        perror("sem_post");
}

static void obsluga_sygnalu(int sig)
{
    (void)sig;
    przerwano = 1;
}

void zainstaluj_obsluge_sygnalow(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_sygnalu;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* bez SA_RESTART: sem_wait zwróci EINTR po Ctrl+C */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

int zarejestruj_proces(shm_t *s, pid_t *pole, const char *kto)
{
    int ok = 1;
    shm_zablokuj(s);
    if (*pole != 0 && *pole != getpid() && kill(*pole, 0) == 0) {
        ok = 0;
    } else {
        *pole = getpid();
    }
    shm_odblokuj(s);
    if (!ok)
        fprintf(stderr, "[%s] Inny proces tego urządzenia już działa (PID %d)\n",
                kto, (int)*pole);
    return ok;
}

void spij(double sekundy)
{
    struct timespec ts;
    ts.tv_sec = (time_t)sekundy;
    ts.tv_nsec = (long)((sekundy - (double)ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR && !przerwano)
        ;
}

double teraz_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void log_msg(const char *kto, const char *fmt, ...)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm;
    localtime_r(&tv.tv_sec, &tm);

    char bufor[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(bufor, sizeof(bufor), fmt, ap);
    va_end(ap);

    printf("[%02d:%02d:%02d.%03ld] [%s] %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
           (long)(tv.tv_usec / 1000), kto, bufor);
    fflush(stdout);
}

const char *nazwa_stanu_centrali(int stan)
{
    switch (stan) {
    case C_W_SPOCZYNKU:                    return "w_spoczynku";
    case C_WYSYLANIE_POLECENIA_POMIARU:    return "wysylanie_polecenia_pomiaru";
    case C_NASLUCHIWANIE:                  return "nasluchiwanie";
    case C_PRZETWARZANIE_DANYCH:           return "przetwarzanie_danych";
    case C_WYSYLANIE_POLECENIA_PODLEWANIA: return "wysylanie_polecenia_podlewania";
    case C_PODLEWANIE_AKTYWNE:             return "podlewanie_aktywne";
    default:                               return "?";
    }
}

const char *nazwa_stanu_czujnika(int stan)
{
    switch (stan) {
    case S_W_SPOCZYNKU:       return "w_spoczynku";
    case S_POMIAR_W_TOKU:     return "pomiar_w_toku";
    case S_TRANSMISJA_DANYCH: return "transmisja_danych";
    default:                  return "?";
    }
}

double gleba_aktualizuj(shm_t *s)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double dt_s = (double)(t.tv_sec - s->gleba_t.tv_sec) +
                  (double)(t.tv_nsec - s->gleba_t.tv_nsec) / 1e9;
    double dt_min = dt_s / s->sek_na_min;
    double tempo = (s->gleba_zraszanie ? GLEBA_WZROST : 0.0) - GLEBA_PAROWANIE;

    s->gleba_W += tempo * dt_min;
    if (s->gleba_W < 0.0)   s->gleba_W = 0.0;
    if (s->gleba_W > 100.0) s->gleba_W = 100.0;
    s->gleba_t = t;
    return s->gleba_W;
}

void gleba_ustaw_zraszanie(shm_t *s, int wlaczone)
{
    gleba_aktualizuj(s);
    s->gleba_zraszanie = wlaczone;
}
