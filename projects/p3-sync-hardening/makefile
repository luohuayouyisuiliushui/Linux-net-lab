CC      := gcc
CFLAGS  := -Wall -Wextra -g -O1 -lpthread
TSAN    := -fsanitize=thread -g -O1 -lpthread

BINS := exp1_race exp1_fix exp1_tsan \
        exp2_deadlock \
        exp3 exp3_if exp3_one \
        exp4 exp4_tsan \
        exp5

all: $(BINS)

exp1_race: exp1_race.c
	$(CC) $(CFLAGS) $< -o $@

exp1_fix: exp1_race.c
	$(CC) -DFIX $(CFLAGS) $< -o $@

exp1_tsan: exp1_race.c
	$(CC) $(TSAN) $< -o $@

exp2_deadlock: exp2_deadlock.c
	$(CC) $(CFLAGS) $< -o $@

exp3: exp3_signal.c
	$(CC) $(CFLAGS) $< -o $@

exp3_if: exp3_signal.c
	$(CC) -DSPURIOUS $(CFLAGS) $< -o $@

exp3_one: exp3_signal.c
	$(CC) -DCLOSE_SIGNAL $(CFLAGS) $< -o $@

exp4: exp4_conservation.c queue.c
	$(CC) $(CFLAGS) $^ -o $@

exp4_tsan: exp4_conservation.c queue.c
	$(CC) $(TSAN) $^ -o $@

exp5: exp5_stop.c queue.c
	$(CC) $(CFLAGS) $^ -o $@

run-all: all
	@echo "===== 1. 竞态 ====="
	./exp1_race || true
	@echo "===== 1b. 竞态修复版 ====="
	./exp1_fix
	@echo "===== 4. 守恒 100 轮 ====="
	./exp4
	@echo "===== 5. 停止路径 ====="
	./exp5

clean:
	rm -f $(BINS) *.o

.PHONY: all clean run-all
