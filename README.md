# System automatycznego podlewania (pamięć współdzielona)

Każde urządzenie (administrator, centrala, czujnik, zraszacz) to osobny proces uruchamiany
w osobnej konsoli. Komunikacja odbywa się przez pamięć współdzieloną POSIX z mutexem
i semaforami procesowymi. Opis etapu II: [ETAP_II.md](ETAP_II.md).

Wymagania: Linux, gcc, make.

```
make
./czujnik     # konsola 1
./zraszacz    # konsola 2
./centrala    # konsola 3
./admin       # konsola 4
```

* Domyślnie 1 minuta systemowa = 1 s. Czas rzeczywisty: `PODLEWANIE_SEK_NA_MIN=60 ./czujnik`
  (zmienną odczytuje pierwszy uruchomiony proces).
* Zamknięcie całego systemu: opcja `9` w konsoli administratora.
* Sprzątanie po awarii: `./admin --reset`.

## Testy

```
./tests/test.sh
```

Skrypt (ok. 2 minuty) uruchamia urządzenia jako osobne procesy i sprawdza:
- pełny cykl pracy i wszystkie przejścia automatów stanów,
- walidację danych administratora,
- brak czujnika i brak zraszacza,
- awarie procesów (`kill -9`, Ctrl+C, śmierć procesu trzymającego mutex),
- jednoczesny start procesów,
- działanie pod obciążeniem.

Na Windowsie projekt działa w WSL2 (`wsl --install`, potem `sudo apt install build-essential`).
