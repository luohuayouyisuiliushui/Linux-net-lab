CC		:= gcc
CFLAGS	:= -Wall -Wextra -g
.PHONY:all clean
all:server
server:server.o
	$(CC) -o $@ $< $(CFLAGS)
client:client.o
	$(CC) -o $@ $< $(CFLAGS)
%.o:%.c
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -f *.o server client