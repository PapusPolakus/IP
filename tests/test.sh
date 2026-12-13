#!/usr/bin/env bash
# Automatyczne testy systemu podlewania. Uruchomienie z katalogu projektu:
#   ./tests/test.sh
# Każde urządzenie jest uruchamiane jako osobny proces (jak w osobnych konsolach),
# a ich wyjście trafia do plików w katalogu tymczasowym.

set -u
cd "$(dirname "$0")/.."

make -s all || exit 1
cc -std=c11 -Wall -Wextra -O2 -o tests/mutex_holder tests/mutex_holder.c common.c \
    -pthread -lrt -lm || exit 1

LOG=$(mktemp -d)
export PODLEWANIE_SEK_NA_MIN=0.2
OK=0
FAIL=0
PIDS=()

pass() { echo "  [OK]   $1"; OK=$((OK + 1)); }
fail() { echo "  [BŁĄD] $1"; FAIL=$((FAIL + 1)); }

# wait_for PLIK WZORZEC SEKUNDY – czeka aż wzorzec pojawi się w pliku
wait_for() {
    local plik=$1 wzor=$2 limit=$3 t=0
    while ! grep -qE -- "$wzor" "$plik" 2>/dev/null; do
        sleep 0.1
        t=$((t + 1))
        [ "$t" -ge $((limit * 10)) ] && return 1
    done
    return 0
}

check() { # check OPIS PLIK WZORZEC SEKUNDY
    if wait_for "$2" "$3" "$4"; then pass "$1"; else fail "$1 (brak: '$3' w $(basename "$2"))"; fi
}

check_not() { # check_not OPIS PLIK WZORZEC
    if grep -qE -- "$3" "$2" 2>/dev/null; then fail "$1"; else pass "$1"; fi
}

count() { grep -cE -- "$2" "$1" 2>/dev/null || true; }

start() { # start NAZWA PLIK_LOGU
    ./"$1" >>"$2" 2>&1 &
    PIDS+=($!)
    echo $!
}

admin() { printf "$1" | ./admin 2>&1; }

stop_all() {
    for p in "${PIDS[@]:-}"; do kill -TERM "$p" 2>/dev/null; done
    sleep 0.5
    for p in "${PIDS[@]:-}"; do kill -9 "$p" 2>/dev/null; done
    wait 2>/dev/null
    PIDS=()
    ./admin --reset >/dev/null
}

alive() { kill -0 "$1" 2>/dev/null; }

trap 'stop_all; rm -rf "$LOG"' EXIT
./admin --reset >/dev/null

# ---------------------------------------------------------------------------
echo "T1. Pełny cykl: pomiar -> podlewanie X -> oczekiwanie Y"
d=$LOG/t1; mkdir -p "$d"
start czujnik "$d/czujnik" >/dev/null
start zraszacz "$d/zraszacz" >/dev/null
start centrala "$d/centrala" >/dev/null
check "centrala: uruchomienie systemu -> pomiar" "$d/centrala" "w_spoczynku -> wysylanie_polecenia_pomiaru : uruchomienie systemu" 3
check "czujnik: w_spoczynku -> pomiar_w_toku" "$d/czujnik" "w_spoczynku -> pomiar_w_toku" 3
check "czujnik: pomiar_w_toku -> transmisja_danych" "$d/czujnik" "pomiar_w_toku -> transmisja_danych" 4
check "czujnik: transmisja_danych -> w_spoczynku" "$d/czujnik" "transmisja_danych -> w_spoczynku" 4
check "centrala: nasluchiwanie -> przetwarzanie_danych" "$d/centrala" "nasluchiwanie -> przetwarzanie_danych" 4
check "centrala: W < W_zad -> wysylanie_polecenia_podlewania" "$d/centrala" "przetwarzanie_danych -> wysylanie_polecenia_podlewania : W = .* < W_zad" 4
check "zraszacz: 0 -> 1" "$d/zraszacz" "0 -> 1 : odebrano polecenie_podlewania = 1" 4
check "centrala: -> podlewanie_aktywne" "$d/centrala" "wysylanie_polecenia_podlewania -> podlewanie_aktywne" 4
check "centrala: upłynął czas X" "$d/centrala" "podlewanie_aktywne -> wysylanie_polecenia_podlewania : upłynął czas X" 10
check "zraszacz: 1 -> 0" "$d/zraszacz" "1 -> 0 : odebrano polecenie_podlewania = 0" 4
check "centrala: -> w_spoczynku po wysłaniu 0" "$d/centrala" "wysylanie_polecenia_podlewania -> w_spoczynku : wysłano polecenie_podlewania = 0" 4
check "centrala: upłynął czas Y -> kolejny pomiar" "$d/centrala" "w_spoczynku -> wysylanie_polecenia_pomiaru : upłynął czas Y" 6

echo "T2. W >= W_zad -> zraszacz pozostaje wyłączony"
admin '1\n5\n0\n' >/dev/null
check "centrala: W >= W_zad -> w_spoczynku" "$d/centrala" "przetwarzanie_danych -> w_spoczynku : W = .* >= W_zad = 5.0%" 10

echo "T3. Zmiana Y w trakcie oczekiwania budzi centralę"
admin '2\n1000\n0\n' >/dev/null
wait_for "$d/centrala" "oczekiwanie Y = 1000.00" 10
n1=$(count "$d/centrala" "upłynął czas Y")
sleep 1
admin '2\n0,5\n0\n' >/dev/null
check "centrala zauważyła zmianę Y (przecinek dziesiętny)" "$d/centrala" "zmienił Y: 1000.00 -> 0.50" 2
sleep 1
n2=$(count "$d/centrala" "upłynął czas Y")
[ "$n2" -gt "$n1" ] && pass "pomiar od razu po skróceniu Y" || fail "pomiar od razu po skróceniu Y"

echo "T4. Walidacja danych administratora"
out=$(admin '1\n-5\n1\n101\n1\nabc\n1\nnan\n1\ninf\n1\n\n1\n1e400\n1\n50xyz\n2\n0\n2\n-1\n2\ninf\n2\nnan\n12\nx\n1\n'"$(printf 'A%.0s' $(seq 300))"'\n3\n0\n')
bledy=$(echo "$out" | grep -c "Błąd:")
[ "$bledy" -eq 13 ] && pass "13 błędnych wartości odrzuconych" || fail "odrzucono $bledy z 13 błędnych wartości"
nieznane=$(echo "$out" | grep -c "Nieznana opcja")
[ "$nieznane" -eq 2 ] && pass "nieprawidłowe opcje menu odrzucone" || fail "nieprawidłowe opcje menu ($nieznane/2)"
echo "$out" | grep -q "W_zad = 5.0 %, Y = 0.50 min" && pass "konfiguracja nienaruszona" || fail "konfiguracja zmieniona przez błędne dane"
out=$(admin '1\n0\n2\n0.1\n3\n0\n')
echo "$out" | grep -q "W_zad = 0.0 %, Y = 0.10 min" && pass "wartości graniczne przyjęte (W_zad = 0)" || fail "wartości graniczne"
admin '1\n100\n0\n' >/dev/null
check "W_zad = 100 -> podlewanie" "$d/centrala" "W_zad = 100.0%, X = " 10

echo "T5. Druga instancja urządzenia odmawia startu"
for u in centrala czujnik zraszacz; do
    timeout 3 ./$u >"$d/dup_$u" 2>&1
    rc=$?
    { [ $rc -ne 0 ] && [ $rc -ne 124 ] && grep -q "już działa" "$d/dup_$u"; } \
        && pass "druga instancja: $u" || fail "druga instancja: $u (rc=$rc)"
done

echo "T6. Zamknięcie systemu w trakcie podlewania (opcja 9)"
wait_for "$d/centrala" "-> podlewanie_aktywne" 10
admin '9\n' >"$d/admin_stop"
sleep 1
running=0
for p in "${PIDS[@]}"; do alive "$p" && running=$((running + 1)); done
[ "$running" -eq 0 ] && pass "wszystkie procesy zakończone" || fail "$running procesów nadal działa"
[ ! -e /dev/shm/podlewanie_shm ] && pass "pamięć współdzielona usunięta" || fail "pamięć współdzielona nie usunięta"
check "zraszacz wyłączony przy zamknięciu" "$d/zraszacz" "zamykanie – wyłączanie zraszacza" 1
stop_all

# ---------------------------------------------------------------------------
echo "T7. Brak czujnika -> 3 próby, pominięcie cyklu, potem normalna praca"
d=$LOG/t7; mkdir -p "$d"
start zraszacz "$d/zraszacz" >/dev/null
start centrala "$d/centrala" >/dev/null
check "ponowienie 2/3" "$d/centrala" "ponowienie \(2/3\)" 7
check "ponowienie 3/3" "$d/centrala" "ponowienie \(3/3\)" 7
check "cykl pominięty" "$d/centrala" "czujnik nie odpowiada – cykl pominięty" 7
start czujnik "$d/czujnik" >/dev/null
check "po starcie czujnika centrala odbiera W" "$d/centrala" "odebrano wartość W" 6
p=$(count "$d/czujnik" "-> pomiar_w_toku")
[ "$p" -le 2 ] && pass "zaległe polecenia nie powodują serii pomiarów" || fail "czujnik wykonał $p pomiarów"
stop_all

echo "T8. Brak zraszacza -> brak potwierdzenia, cykl przerwany; zraszacz startuje później"
d=$LOG/t8; mkdir -p "$d"
start czujnik "$d/czujnik" >/dev/null
start centrala "$d/centrala" >/dev/null
check "brak potwierdzenia od zraszacza" "$d/centrala" "brak potwierdzenia od zraszacza" 8
check "cykl przerwany" "$d/centrala" "zraszacz nie potwierdził włączenia – cykl przerwany" 6
start zraszacz "$d/zraszacz" >/dev/null
check "zraszacz po starcie wykonuje cykl podlewania" "$d/zraszacz" "0 -> 1" 10
check "i wyłącza się po X" "$d/zraszacz" "1 -> 0" 15
stop_all

echo "T9. kill -9 centrali w trakcie podlewania -> nowa centrala wyłącza zraszacz"
d=$LOG/t9; mkdir -p "$d"
start czujnik "$d/czujnik" >/dev/null
start zraszacz "$d/zraszacz" >/dev/null
cp=$(start centrala "$d/centrala")
wait_for "$d/centrala" "-> podlewanie_aktywne" 6
kill -9 "$cp"
sleep 0.5
start centrala "$d/centrala2" >/dev/null
check "nowa centrala wykrywa włączony zraszacz" "$d/centrala2" "zraszacz jest włączony po poprzedniej sesji" 3
check "zraszacz wyłączony" "$d/centrala2" "zraszacz potwierdził status_zraszacza = 0" 3

echo "T10. Ctrl+C (SIGINT) każdego urządzenia i ponowne uruchomienie"
for u in czujnik zraszacz centrala; do
    pid=$(pgrep -n -x "$u")
    kill -INT "$pid"
    sleep 2
    if alive "$pid"; then fail "$u nie zakończył się po SIGINT"; else pass "$u kończy się po SIGINT"; fi
done
out=$(admin '3\n0\n')
[ "$(echo "$out" | grep -c 'nie działa')" -eq 3 ] && pass "procesy wyrejestrowane" || fail "procesy nie wyrejestrowane"
start czujnik "$d/czujnik_r" >/dev/null
start zraszacz "$d/zraszacz_r" >/dev/null
start centrala "$d/centrala_r" >/dev/null
check "praca po ponownym uruchomieniu" "$d/centrala_r" "odebrano wartość W" 5

echo "T11. Proces ginie trzymając mutex (mutex robust)"
./tests/mutex_holder >/dev/null 2>&1
out=$(timeout 5 bash -c "printf '3\n0\n' | ./admin" 2>&1)
rc=$?
[ $rc -eq 0 ] && pass "brak zakleszczenia po śmierci właściciela muteksu" || fail "admin zawiesił się (rc=$rc)"
echo "$out" | grep -q "przywracanie spójności" && pass "EOWNERDEAD obsłużony" \
    || { grep -q "przywracanie spójności" "$d"/*_r && pass "EOWNERDEAD obsłużony (inny proces)" || fail "brak obsługi EOWNERDEAD"; }
check "system dalej działa" "$d/centrala_r" "upłynął czas Y" 6
stop_all

# ---------------------------------------------------------------------------
echo "T12. Jednoczesny start wszystkich procesów (wyścig przy inicjalizacji) x15"
d=$LOG/t12; mkdir -p "$d"
okr=0
for i in $(seq 15); do
    rm -f "$d"/*
    ./czujnik >"$d/czujnik" 2>&1 & a=$!
    ./zraszacz >"$d/zraszacz" 2>&1 & b=$!
    ./centrala >"$d/centrala" 2>&1 & c=$!
    if wait_for "$d/centrala" "zraszacz potwierdził status_zraszacza = 1" 5 \
        && [ "$(cat "$d"/* | grep -c 'utworzono pamięć')" -eq 1 ]; then
        okr=$((okr + 1))
    fi
    kill -TERM $a $b $c 2>/dev/null; wait 2>/dev/null
    ./admin --reset >/dev/null
done
[ "$okr" -eq 15 ] && pass "15/15 poprawnych startów, segment tworzony dokładnie raz" || fail "$okr/15 poprawnych startów"

echo "T13. Test obciążeniowy: krótkie Y + ciągłe zmiany konfiguracji (40 s)"
d=$LOG/t13; mkdir -p "$d"
PODLEWANIE_SEK_NA_MIN=0.05 start czujnik "$d/czujnik" >/dev/null
start zraszacz "$d/zraszacz" >/dev/null
start centrala "$d/centrala" >/dev/null
end=$((SECONDS + 40))
while [ $SECONDS -lt $end ]; do
    admin "1\n$((RANDOM % 101))\n2\n0.$((RANDOM % 9 + 1))\n0\n" >/dev/null
    sleep 0.2
done
cykle=$(count "$d/centrala" "-> nasluchiwanie")
odp=$(count "$d/centrala" "nasluchiwanie -> przetwarzanie_danych")
wl=$(count "$d/zraszacz" "0 -> 1")
wyl=$(count "$d/zraszacz" "1 -> 0")
echo "       cykli pomiarowych: $cykle, odpowiedzi: $odp, włączeń: $wl, wyłączeń: $wyl"
[ "$cykle" -ge 15 ] && pass "system wykonuje cykle pod obciążeniem" || fail "za mało cykli ($cykle)"
[ $((cykle - odp)) -le 1 ] && pass "każde polecenie pomiaru dostało odpowiedź" || fail "brak odpowiedzi na $((cykle - odp)) poleceń"
[ $((wl - wyl)) -ge 0 ] && [ $((wl - wyl)) -le 1 ] && pass "włączenia i wyłączenia zraszacza w parach" || fail "niesparowane włączenia/wyłączenia"
check_not "brak utraconych potwierdzeń" "$d/centrala" "brak potwierdzenia|nie odpowiada"
running=0
for p in "${PIDS[@]}"; do alive "$p" && running=$((running + 1)); done
[ "$running" -eq 3 ] && pass "wszystkie procesy działają" || fail "działa $running/3 procesów"
admin '9\n' >/dev/null
sleep 1
running=0
for p in "${PIDS[@]}"; do alive "$p" && running=$((running + 1)); done
[ "$running" -eq 0 ] && pass "zamknięcie po teście obciążeniowym" || fail "$running procesów nie zakończyło się"
stop_all

# ---------------------------------------------------------------------------
echo "T14. Brak błędów pamięci / niezdefiniowanego zachowania w logach"
if grep -rqE "runtime error|AddressSanitizer|LeakSanitizer" "$LOG"; then
    fail "sanitizer zgłosił błąd:"; grep -rE "runtime error|AddressSanitizer|LeakSanitizer" "$LOG" | head
else
    pass "brak zgłoszeń sanitizera"
fi

echo
echo "Wynik: $OK OK, $FAIL błędów"
[ "$FAIL" -eq 0 ]
