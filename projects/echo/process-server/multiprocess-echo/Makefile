CC := gcc
.PHONY : all clean
all : server client
% : %.c
	$(CC) -g $< -o $@
clean:
	- rm -rf server
	- rm -rf client