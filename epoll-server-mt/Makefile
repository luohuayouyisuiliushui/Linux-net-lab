# 多线程版（one loop per thread）
#   make            编译 build/epoll_server_mt
#   make clean      清理
#
# 与单线程版共用同一套 8 字节定长帧协议，因此 epoll-server/test/test_client.py
# 可以直接拿来做端到端验证，不需要复制客户端代码。
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2 -pthread
CPPFLAGS += -Iinclude

BUILD_DIR := build
SRCS      := $(wildcard src/*.cpp)
OBJS      := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))
SERVER    := $(BUILD_DIR)/epoll_server_mt

all: $(SERVER)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(SERVER): $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
