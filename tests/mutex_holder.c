/*
 * Pomocnik testu: zajmuje mutex w pamięci współdzielonej i kończy się
 * bez jego zwolnienia (symulacja awarii procesu w sekcji krytycznej).
 */
#define _GNU_SOURCE
#include "../common.h"

#include <unistd.h>

int main(void)
{
    shm_t *s = shm_podlacz("TEST");
    shm_zablokuj(s);
    _exit(0);
}
