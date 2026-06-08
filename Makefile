CC = gcc
CFLAGS = -Wall -Wextra -std=c11

TARGETS = ServerTrd trader analyst ticker

all: $(TARGETS)

ServerTrd: ServerTrd.c
	$(CC) $(CFLAGS) -o ServerTrd ServerTrd.c

trader: trader.c
	$(CC) $(CFLAGS) -o trader trader.c

analyst: analyst.c
	$(CC) $(CFLAGS) -o analyst analyst.c

ticker: ticker.c
	$(CC) $(CFLAGS) -o ticker ticker.c

clean:
	rm -f $(TARGETS) *.o