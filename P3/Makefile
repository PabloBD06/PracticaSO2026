# Autor1: Pablo Bea Dopazo login: pablo.bea.dopazo
# Autor2: Szymon Arthur Zieba Glaz login: szymon.zieba

CC = gcc
CFLAGS = -Wall -Wextra -g

.PHONY: all clean

all: p3

p3: p3.o shellCommands.o memoryCommands.o processCommands.o dynamicList.o
	$(CC) $(CFLAGS) $^ -o $@

p3.o: p3.c shellCommands.h memoryCommands.h processCommands.h dynamicList.h
	$(CC) $(CFLAGS) -c p3.c

shellCommands.o: shellCommands.c shellCommands.h dynamicList.h
	$(CC) $(CFLAGS) -c shellCommands.c

memoryCommands.o: memoryCommands.c memoryCommands.h dynamicList.h
	$(CC) $(CFLAGS) -c memoryCommands.c

processCommands.o: processCommands.c processCommands.h dynamicList.h
	$(CC) $(CFLAGS) -c processCommands.c

dynamicList.o: dynamicList.c dynamicList.h
	$(CC) $(CFLAGS) -c dynamicList.c

clean:
	rm -f *.o p3
