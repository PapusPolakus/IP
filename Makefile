CC      ?= gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2
LDLIBS  := -pthread -lrt -lm

PROGRAMY := admin centrala czujnik zraszacz

all: $(PROGRAMY)

$(PROGRAMY): %: %.c common.c common.h
	$(CC) $(CFLAGS) -o $@ $< common.c $(LDLIBS)

clean:
	rm -f $(PROGRAMY)

reset: admin
	./admin --reset

.PHONY: all clean reset
