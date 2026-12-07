CC = gcc
CFLAGS = -O2 -std=c11 -Wall -Wextra -Werror -pedantic
LDLIBS = -pthread

.PHONY: all clean report
all: dice
dice: src/main.c src/simulation.c src/simulation.h
	$(CC) $(CFLAGS) -o $@ src/main.c src/simulation.c $(LDLIBS)
report:
	$(MAKE) -C report
clean:
	rm -f dice
