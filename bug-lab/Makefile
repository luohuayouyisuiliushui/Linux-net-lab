CC:=gcc
CFLAGS:=-Wall -Wextra -Werror -g 
target:=heap_overflow null_deref infinite_loop use_after_free zombie_process
.PHONY:all clean
all:$(target)
zombie_process:zombie_process.o
use_after_free:use_after_free.o
infinite_loop:infinite_loop.o
heap_overflow:heap_overflow.o
null_deref:null_deref.o
%.o:%.c
	$(CC) $(CFLAGS) -c $< -o $@
%:%.o
	$(CC) -g $< -o $@
clean:
	-rm -f *.o $(target)
