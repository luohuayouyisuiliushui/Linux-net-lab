CC 		?= cc
CFLAGS 	?= -O2 -g -Wall -Wextra -std=gnu11
TARGET	:= threadpool
SRCS	:= main.c threadpool.c
OBJS	:= $(SRCS:.c=.o)
all:$(TARGET)
$(TARGET):$(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)
%.o : %.c threadpool.h
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -f $(OBJS) $(TARGET)
.PHONY: all static clean