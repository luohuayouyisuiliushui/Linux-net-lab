CC      := gcc
CFLAGS  := -Wall -Wextra -g -O1
ASAN    := -fsanitize=address -g -O1

PROTO   := proto.c

BINS := server client_framed client_pipeline client_badframe

all: $(BINS)

server: server.c $(PROTO)
	$(CC) $(CFLAGS) $^ -o $@

client_framed: client_framed.c $(PROTO)
	$(CC) $(CFLAGS) $^ -o $@

client_pipeline: client_pipeline.c $(PROTO)
	$(CC) $(CFLAGS) $^ -o $@

client_badframe: client_badframe.c $(PROTO)
	$(CC) $(CFLAGS) $^ -o $@

asan-server: server.c $(PROTO)
	$(CC) $(ASAN) $^ -o $@

test: all
	./run_tests.sh

clean:
	rm -f $(BINS) asan-server *.o

.PHONY: all test clean
