CC      := gcc
CFLAGS  := -Wall -Wextra -g -fsanitize=address
LDFLAGS := -fsanitize=address -lpthread
all     : tcp_pool_server client_stress
tcp_pool_server:server.o threadpool.o proto.o
	$(CC) $^ -o $@ $(LDFLAGS)
client_stress:client.o proto.o
	$(CC) $^ -o $@ $(LDFLAGS)
%.o:%.c 
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -f *.o tcp_pool_server client_stress