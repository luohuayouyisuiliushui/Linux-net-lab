CC		:= gcc
CFLAGS	:= -Wall -Wextra -Werror -g 
.PHONY:clean all
all:select_server poll_server
%.o : %.c
	$(CC) $(CFLAGS) -c $< -o $@
select_server : select_server.o
	$(CC) $< -o $@
poll_server : poll_server.o
	$(CC) $< -o $@
clean:
	rm -f *.o select_server
