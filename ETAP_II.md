# Etap II – System automatycznego podlewania

Projekt składa się z czterech niezależnych procesów, które odpowiadają aktorom z etapu I.
Każdy proces działa w osobnej konsoli. Procesy komunikują się wyłącznie przez jeden
segment **pamięci współdzielonej POSIX** (`/podlewanie_shm`).

| Proces (konsola) | Plik          | Aktor                             |
|------------------|---------------|-----------------------------------|
| `./admin`        | `admin.c`     | Administrator                     |
| `./centrala`     | `centrala.c`  | Centralna jednostka sterująca     |
| `./czujnik`      | `czujnik.c`   | Czujnik wilgotności gleby         |
| `./zraszacz`     | `zraszacz.c`  | Zraszacz                          |
| –                | `common.c/.h` | wspólna struktura pamięci i synchronizacja |

---

## 1. Opis algorytmu działania / obsługi

### 1.1 Obsługa (uruchomienie)

```
make                       # kompilacja
./czujnik                  # konsola 1
./zraszacz                 # konsola 2
./centrala                 # konsola 3
./admin                    # konsola 4 – menu administratora
```

* Procesy można uruchamiać w dowolnej kolejności. Pierwszy z nich tworzy i inicjalizuje segment
  pamięci, a kolejne się do niego podłączają.
* Skala czasu: domyślnie 1 minuta systemowa trwa 1 s (tryb demonstracyjny). Czas rzeczywisty
  daje uruchomienie pierwszego procesu z `PODLEWANIE_SEK_NA_MIN=60`.
* Menu administratora:
  * `1` – ustawienie `W_zad` z zakresu [0, 100] %,
  * `2` – ustawienie `Y` (> 0 min),
  * `3` – podgląd stanu wszystkich urządzeń,
  * `9` – zamknięcie całego systemu i usunięcie pamięci współdzielonej,
  * `0` – wyjście tylko z konsoli administratora.
* Po awarii (np. `kill -9`) pozostałości IPC usuwa `./admin --reset`.
* Wartości domyślne przed konfiguracją przez administratora: `W_zad = 50 %`, `Y = 5 min`.

### 1.2 Algorytm – Centrala (automat stanów z etapu I)

```
stan := w_spoczynku; pierwszy := prawda
pętla dopóki nie zamknięto systemu:
  w_spoczynku:
      jeśli pierwszy                 -> wysylanie_polecenia_pomiaru   (uruchomienie systemu)
      inaczej czekaj Y (Y czytane na bieżąco, budzenie po zmianie konfiguracji)
                                     -> wysylanie_polecenia_pomiaru   (upłynął Y)
  wysylanie_polecenia_pomiaru:
      [mutex] polecenie_pomiaru := START_POMIAR; nr_pomiaru++ [/mutex]
      V(sem_pomiar)                  -> nasluchiwanie
  nasluchiwanie:
      P(sem_wynik) z limitem czasu; przyjmij W tylko gdy nr_odpowiedzi == nr_pomiaru
      odebrano W                     -> przetwarzanie_danych
      brak odpowiedzi (do 3 prób)    -> wysylanie_polecenia_pomiaru   (obsługa błędu)
      po 3 nieudanych próbach        -> w_spoczynku                    (obsługa błędu)
  przetwarzanie_danych:
      [mutex] odczytaj W_zad [/mutex]
      W <  W_zad: X := (W_zad - W) / (v_podlewania - v_parowania); polecenie := 1
                                     -> wysylanie_polecenia_podlewania
      W >= W_zad                     -> w_spoczynku
  wysylanie_polecenia_podlewania:
      [mutex] polecenie_podlewania := polecenie; nr_polecenia++ [/mutex]; V(sem_podlewanie)
      czekaj na potwierdzenie status_zraszacza (P(sem_status), limit czasu)
      polecenie = 1                  -> podlewanie_aktywne (start odliczania X)
      polecenie = 0                  -> w_spoczynku
  podlewanie_aktywne:
      odliczaj X                     -> wysylanie_polecenia_podlewania (polecenie := 0)
przy zamykaniu: jeśli zraszacz włączony -> wyślij polecenie_podlewania = 0
```

Czas podlewania X jest liczony tak, aby wilgotność wzrosła o różnicę `W_zad − W`. Zraszacz
podnosi wilgotność o 6 %/min, a jednocześnie gleba traci 1,5 %/min (parowanie), więc
X = (W_zad − W) / 4,5 [min].

### 1.3 Algorytm – Czujnik

```
pętla:
  w_spoczynku:       P(sem_pomiar)
                     [mutex] odczytaj i wyzeruj polecenie_pomiaru, zapamiętaj nr [/mutex]
                     jeśli polecenie == START_POMIAR -> pomiar_w_toku
  pomiar_w_toku:     wykonaj pomiar (≈1,5 s), wyznacz W ∈ [0,100] -> transmisja_danych
  transmisja_danych: [mutex] W := wynik; nr_odpowiedzi := nr [/mutex]; V(sem_wynik)
                     -> w_spoczynku
```

### 1.4 Algorytm – Zraszacz

```
status := 0
pętla:
  P(sem_podlewanie)
  [mutex] odczytaj polecenie_podlewania i nr [/mutex]
  status := polecenie   (0 -> 1 lub 1 -> 0)
  [mutex] status_zraszacza := status; nr_potwierdzenia := nr [/mutex]; V(sem_status)
przy zamykaniu: status := 0
```

### 1.5 Algorytm – Administrator

```
pętla (menu):
  ustaw W_zad / Y: walidacja zakresu
                   [mutex] zapis wartości, wersja_konfiguracji++ [/mutex]
                   V(sem_konfiguracja)          – obudzenie centrali czekającej Y
  podgląd:         [mutex] kopia całej struktury [/mutex], wypisanie
  zamknięcie:      [mutex] zamknij := 1 [/mutex]; V(...) na wszystkich semaforach;
                   czekaj na wyrejestrowanie procesów; shm_unlink
```

### 1.6 Przebieg jednego cyklu

```
Admin          Centrala                     Czujnik                Zraszacz
  |  W_zad, Y      |                           |                      |
  |--------------->| (zapis do shm + V(konf))  |                      |
  |                |--- polecenie_pomiaru ---->|                      |
  |                |    (nasluchiwanie)        | pomiar_w_toku        |
  |                |<-------- W --------------| transmisja_danych    |
  |                | przetwarzanie: W < W_zad  |                      |
  |                |---------- polecenie_podlewania = 1 ------------->| 0 -> 1
  |                |<--------- status_zraszacza = 1 ------------------|
  |                | podlewanie_aktywne (X)    |                      |
  |                |---------- polecenie_podlewania = 0 ------------->| 1 -> 0
  |                |<--------- status_zraszacza = 0 ------------------|
  |                | w_spoczynku (Y)           |                      |
```

---

## 2. Analiza problemu pod kątem współbieżności

1. **Cztery niezależne procesy.** Każde urządzenie ma własny wątek sterowania, działa
   w osobnej konsoli i nie zna kolejności uruchomienia pozostałych procesów.
2. **Administrator jest w pełni asynchroniczny** wobec reszty systemu. Może zmienić `W_zad`
   lub `Y` w dowolnym momencie: gdy centrala czeka Y, porównuje W z W_zad albo podlewa.
   * Zmiana `Y` działa od razu: centrala jest budzona semaforem i przelicza pozostały czas.
   * Zmiana `W_zad` działa od najbliższego porównania. Raz obliczony czas X nie zmienia się,
     zgodnie z automatem z etapu I.
3. **Centrala–czujnik oraz centrala–zraszacz** to współbieżne pary typu żądanie–odpowiedź.
   Centrala nie może zakładać, że partner działa, ani że odpowie w określonym czasie. Dlatego
   oczekiwanie ma limit czasu, a odpowiedzi mają numery sekwencyjne.
4. **Czujnik i zraszacz** nie komunikują się ze sobą bezpośrednio. Fizycznie zraszacz zmienia
   jednak wilgotność, którą mierzy czujnik. W symulacji obie strony korzystają ze wspólnego
   modelu gleby (`gleba_W`), więc dostęp do niego też wymaga ochrony.
5. **Współbieżność w czasie (zegar).** Czekanie Y i odliczanie X to oczekiwanie z limitem czasu
   na semaforze, a nie `sleep`. Dzięki temu proces można w każdej chwili obudzić (zmiana
   konfiguracji, zamknięcie) i nie zużywa on procesora (brak aktywnego czekania).
6. **Start, zamknięcie i awarie.** Procesy mogą wystartować jednocześnie, czyli konkurować
   o utworzenie segmentu. Mogą też zakończyć się w dowolnym momencie: przez Ctrl+C, przez
   zamknięcie przez administratora albo przez awarię, nawet trzymając mutex.

Sekcje krytyczne (fragmenty kodu z dostępem do pól segmentu) występują w każdym procesie.
Ich wzajemne wykluczanie zapewnia jeden mutex.

---

## 3. Analiza komunikacji pomiędzy procesami

### 3.1 Mechanizm

* **Pamięć współdzielona:** `shm_open("/podlewanie_shm") + ftruncate + mmap(MAP_SHARED)`.
  Jeden segment zawiera strukturę `shm_t` (`common.h`).
* **Wzajemne wykluczanie:** `pthread_mutex_t` w segmencie z atrybutami
  `PTHREAD_PROCESS_SHARED` i `PTHREAD_MUTEX_ROBUST`.
* **Powiadamianie:** nienazwane semafory `sem_t` w segmencie (`sem_init(..., pshared = 1, 0)`).
  Wartość semafora oznacza „w skrzynce jest nowa wiadomość”.
* **Inicjalizacja:** nazwany semafor `/podlewanie_init` (wartość 1) razem z `O_CREAT | O_EXCL`
  i polem `magic`.

Każda wiadomość z etapu I ma w segmencie swoją „skrzynkę”: pole z wartością, numer
sekwencyjny i semafor powiadamiający.

### 3.2 Wymieniane informacje i sposób dostępu

| Dane (pole w `shm_t`) | Zakres | Zapis (w) | Odczyt (r) | Dostęp | Powiadomienie |
|---|---|---|---|---|---|
| `W_zad` (wartosc_W_zad) | [0, 100] % | Administrator | Centrala, Admin (podgląd) | wyłączny (mutex) | `sem_konfiguracja` |
| `Y` (interwal_Y) | > 0 min | Administrator | Centrala, Admin | wyłączny (mutex) | `sem_konfiguracja` |
| `polecenie_pomiaru`, `nr_pomiaru` | {START_POMIAR} | Centrala (ustawia), Czujnik (zeruje po odbiorze) | Czujnik | wyłączny (mutex) | `sem_pomiar` |
| `W`, `nr_odpowiedzi` (wartosc_wilgotnosci) | [0, 100] % | Czujnik | Centrala, Admin | wyłączny (mutex) | `sem_wynik` |
| `polecenie_podlewania`, `nr_polecenia_podlewania` | {0, 1} | Centrala | Zraszacz | wyłączny (mutex) | `sem_podlewanie` |
| `status_zraszacza`, `nr_potwierdzenia` | {0, 1} | Zraszacz | Centrala, Admin | wyłączny (mutex) | `sem_status` |
| `stan_centrali` / `stan_czujnika`, `ostatnie_X` | stany automatu | Centrala / Czujnik | Admin (podgląd) | wyłączny (mutex) | – |
| `pid_*` (rejestracja urządzeń) | PID | każdy proces swoje pole | Admin, ten sam typ procesu | wyłączny (mutex) | – |
| `zamknij` | {0, 1} | Administrator | wszyscy | wyłączny (mutex) | V na wszystkich semaforach |
| `gleba_*` (symulacja środowiska) | [0, 100] % | Zraszacz (zmiana zraszania), Czujnik (aktualizacja) | Czujnik, Admin | wyłączny (mutex) | – |
| `sek_na_min`, `magic` | stałe | proces inicjujący (raz) | wszyscy | **dzielony**, bez blokady (niezmienne po inicjalizacji) | – |
| semafory, mutex | – | – | wszyscy | operacje atomowe | – |

Wszystkie pola zmienne chroni ten sam mutex, więc dostęp do nich jest **wyłączny** także przy
samym odczycie. Odczyty administratora są rzadkie, więc blokada czytelników i pisarzy
(dostęp dzielony dla wielu czytelników) nie dałaby zauważalnego zysku, a zwiększyłaby
złożoność. Tylko stałe ustawiane przy inicjalizacji są czytane bez blokady (dostęp dzielony).

### 3.3 Problemy wynikające ze współbieżności i ich rozwiązania

| # | Problem | Gdzie mógłby wystąpić | Zastosowane rozwiązanie |
|---|---|---|---|
| 1 | **Wyścig danych (data race)** – jednoczesny zapis i odczyt tego samego pola | np. admin zapisuje `W_zad`, gdy centrala go czyta; czujnik zapisuje `W` w trakcie odczytu przez centralę | Każdy dostęp do pól segmentu odbywa się w sekcji krytycznej chronionej mutexem procesowym. Pary powiązanych pól (wartość + numer) zapisuje się i czyta w jednej sekcji, więc są spójne. Admin robi pod mutexem migawkę całej struktury. |
| 2 | **Aktywne czekanie / zgubione powiadomienie** | odpytywanie flagi w pętli marnuje CPU; flaga ustawiona między sprawdzeniem a uśpieniem zostaje przeoczona | Semafory zliczające: `V()` wykonane, zanim odbiorca zacznie czekać, „czeka” w liczniku, więc powiadomienie nie ginie. Odbiorca śpi w `sem_wait` lub `sem_clockwait`. |
| 3 | **Spóźniona lub nieaktualna odpowiedź** | czujnik odpowiada po upływie limitu czasu, a centrala wysłała już nowe żądanie; w liczniku semafora zostają nadmiarowe `V()` | Numery sekwencyjne: centrala przyjmuje `W` tylko gdy `nr_odpowiedzi == nr_pomiaru`, a status zraszacza tylko gdy `nr_potwierdzenia == nr_polecenia` i wartość się zgadza. Pozostałe odpowiedzi są odrzucane. |
| 4 | **Zdublowane polecenie** | po kilku ponowieniach czujnik dostaje kilka `V(sem_pomiar)` naraz | Czujnik „konsumuje” polecenie (zeruje `polecenie_pomiaru` pod mutexem) i odpowiada na najnowszy numer, więc nadmiarowe przebudzenia nie powodują dodatkowych pomiarów. Zraszacz jest idempotentny: ponowne polecenie tej samej wartości nie zmienia stanu. |
| 5 | **Zakleszczenie (deadlock)** | proces czeka na semafor, trzymając mutex, którego potrzebuje nadawca | Zasada: **nigdy nie czekamy na semafor ani nie śpimy, trzymając mutex**. Sekcje krytyczne są krótkie i nieblokujące. Jest tylko jeden mutex, więc nie powstaje cykl kolejności blokad. |
| 6 | **Zakleszczenie przez brak partnera** | centrala czeka w nieskończoność na czujnik lub zraszacz, który nie działa albo uległ awarii | Każde oczekiwanie na odpowiedź ma limit czasu: czujnik 5 s (3 próby, potem cykl jest pomijany), zraszacz 3 s (gdy brak potwierdzenia włączenia, centrala wysyła 0 i przerywa cykl). |
| 7 | **Śmierć procesu trzymającego mutex** | `kill -9` w trakcie sekcji krytycznej blokuje na zawsze wszystkie pozostałe procesy | Mutex `ROBUST`: następny proces dostaje `EOWNERDEAD`, woła `pthread_mutex_consistent()` i kontynuuje. |
| 8 | **Wyścig przy inicjalizacji** | dwa procesy startują naraz i oba inicjalizują segment (podwójne `sem_init` i `pthread_mutex_init`) | Nazwany semafor `/podlewanie_init` serializuje podłączanie. Segment tworzy tylko proces, któremu udało się `shm_open(O_CREAT | O_EXCL)`. Pole `magic` jest ustawiane na końcu inicjalizacji i sprawdzane przez pozostałych. |
| 9 | **Dwie instancje tego samego urządzenia** | dwie centrale wysyłają sprzeczne polecenia | Rejestracja PID pod mutexem. Drugi proces odmawia startu, jeśli zarejestrowany PID nadal żyje (`kill(pid, 0)`). |
| 10 | **Zmiana konfiguracji w trakcie cyklu** | centrala czeka Y, a admin skraca Y; `W_zad` zmienione w trakcie podlewania | `V(sem_konfiguracja)` budzi centralę, która przelicza termin pomiaru. `W_zad` jest odczytywane raz w stanie `przetwarzanie_danych`, więc decyzja i obliczenie X używają jednej, spójnej wartości. |
| 11 | **Zamknięcie systemu / zraszacz pozostawiony włączony** | proces czeka na semaforze i nie zauważa zamknięcia; centrala ginie w trakcie podlewania | Admin ustawia `zamknij = 1` i wykonuje `V()` na wszystkich semaforach. Każdy proces po przebudzeniu sprawdza flagę. Przy Ctrl+C centrala wysyła `polecenie_podlewania = 0`, a zraszacz zawsze kończy pracę w stanie 0. Po awarii centrali (`kill -9`) nowa centrala na starcie wykrywa włączony zraszacz i go wyłącza. |
| 12 | **Skok zegara systemowego** | zmiana czasu w systemie skraca lub wydłuża oczekiwanie Y / X | Limity czasu liczone są względem `CLOCK_MONOTONIC` (`sem_clockwait`). |

Administrator odrzuca wartości spoza zakresu oraz dane, które nie są liczbą skończoną (`abc`,
pusta linia, `nan`, `inf`, `1e400`, `50xyz`, zbyt długa linia). Jako separator dziesiętny
przyjmuje kropkę lub przecinek.

### 3.4 Weryfikacja

Skrypt `tests/test.sh` automatycznie sprawdza każdy z powyższych problemów: wszystkie przejścia
automatów, walidację danych, brak partnera, `kill -9`, Ctrl+C, śmierć procesu trzymającego
mutex, jednoczesny start (15 powtórzeń) oraz pracę pod obciążeniem z ciągłymi zmianami
konfiguracji. Wynik: 53/53 testów zaliczonych, również na kompilacji z AddressSanitizer
i UndefinedBehaviorSanitizer.

### 3.5 Ograniczenia

* Po `kill -9` procesu jego pole `pid_*` zostaje w segmencie. Nie blokuje to jednak ponownego
  uruchomienia, bo sprawdzane jest, czy ten PID nadal żyje.
* Model gleby to symulacja środowiska fizycznego (zastępuje rzeczywisty pomiar). Nie jest
  częścią protokołu komunikacji urządzeń.
