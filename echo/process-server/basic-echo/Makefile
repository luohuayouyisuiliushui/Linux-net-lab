.PHONY: clean all
CC:=gcc
target:=client server
all:$(target)
client:client.o
server:server.o
%:%.o
	$(CC) -o $@ $^
%.o:%.c	
	$(CC) -c $< -o $@
clean:
	- rm -rf target %.o 

