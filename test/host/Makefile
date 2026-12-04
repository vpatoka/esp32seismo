# Host tests for the pure-logic modules. make -C test/host
CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra -Werror -std=c11 -D_DEFAULT_SOURCE
MAIN    := ../../main

all: test_rtc_disc test_mains_phase
	./test_rtc_disc
	./test_mains_phase

test_rtc_disc: test_rtc_disc.c $(MAIN)/rtc_disc.c $(MAIN)/rtc_disc.h
	$(CC) $(CFLAGS) -I$(MAIN) -o $@ test_rtc_disc.c $(MAIN)/rtc_disc.c -lm

test_mains_phase: test_mains_phase.c $(MAIN)/mains_phase.c $(MAIN)/mains_phase.h
	$(CC) $(CFLAGS) -I$(MAIN) -o $@ test_mains_phase.c $(MAIN)/mains_phase.c -lm

clean:
	rm -f test_rtc_disc test_mains_phase

.PHONY: all clean
