# Host tests for the pure-logic modules. make -C test/host
CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra -Werror -std=c11 -D_DEFAULT_SOURCE
MAIN    := ../../main

all: test_rtc_disc
	./test_rtc_disc

test_rtc_disc: test_rtc_disc.c $(MAIN)/rtc_disc.c $(MAIN)/rtc_disc.h
	$(CC) $(CFLAGS) -I$(MAIN) -o $@ test_rtc_disc.c $(MAIN)/rtc_disc.c -lm

clean:
	rm -f test_rtc_disc

.PHONY: all clean
