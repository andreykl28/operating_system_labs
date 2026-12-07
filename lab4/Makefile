CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -pedantic -O2

.PHONY: all clean
all: parent child

parent child: %: src/%.c src/ipc.c src/ipc.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $(LDFLAGS) -o $@ src/$@.c src/ipc.c $(LDLIBS)

clean:
	rm -f parent child

.PHONY: report
report:
	$(MAKE) -C report
