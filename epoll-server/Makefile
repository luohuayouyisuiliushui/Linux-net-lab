# epoll ET reactor server（单线程版）
# 用法:
#   make                 编译服务端与测试客户端
#   make server          只编服务端
#   make client          只编测试客户端
#   make asan            ASan+UBSan 版本（输出到 build-asan/）
#   make run ARGS="-p 2222"   启动并把日志写入 logs/server.log
#   make test            跑端到端测试
#   make clean           清理构建产物
#   make help            显示本帮助
#
# 编译期参数可通过命令行覆盖，例如:
#   make NET_MAX_BODY_LEN=4096 NET_EVENTS_MAX=128

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2
CPPFLAGS += -Iinclude
LDFLAGS  ?=
LDLIBS   += -pthread

BUILD_DIR := build
SRC_DIR   := src
INC_DIR   := include
TEST_DIR  := test
LOG_DIR   := logs

# ---- 编译期可调参数（对应 include/config.hpp 中的 #ifndef 默认值）----
NET_MAX_BODY_LEN     ?= 1024
NET_BACKLOG          ?= 128
NET_EVENTS_MAX       ?= 64
NET_READ_BUF_SIZE    ?= 4096
NET_BUFFER_INIT_SIZE ?= 1024
NET_LOG_PER_PACKET   ?= 0
NET_SEND_HIGH_WATER  ?= 1048576
NET_MAX_CONNECTIONS  ?= 10000
NET_IDLE_TIMEOUT_SEC ?= 300
NET_TIMER_TICK_SEC   ?= 10

DEFINES := \
	-DNET_MAX_BODY_LEN=$(NET_MAX_BODY_LEN) \
	-DNET_BACKLOG=$(NET_BACKLOG) \
	-DNET_EVENTS_MAX=$(NET_EVENTS_MAX) \
	-DNET_READ_BUF_SIZE=$(NET_READ_BUF_SIZE) \
	-DNET_BUFFER_INIT_SIZE=$(NET_BUFFER_INIT_SIZE) \
	-DNET_LOG_PER_PACKET=$(NET_LOG_PER_PACKET) \
	-DNET_SEND_HIGH_WATER=$(NET_SEND_HIGH_WATER) \
	-DNET_MAX_CONNECTIONS=$(NET_MAX_CONNECTIONS) \
	-DNET_IDLE_TIMEOUT_SEC=$(NET_IDLE_TIMEOUT_SEC) \
	-DNET_TIMER_TICK_SEC=$(NET_TIMER_TICK_SEC)

# ---- 目标文件 ----
SERVER_SRCS := $(wildcard $(SRC_DIR)/*.cpp)
SERVER_OBJS := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SERVER_SRCS))
SERVER_BIN  := $(BUILD_DIR)/epoll_server

CLIENT_SRC := $(TEST_DIR)/test_client.cpp
CLIENT_BIN := $(BUILD_DIR)/test_client

HEADERS := $(wildcard $(INC_DIR)/*.hpp)

.PHONY: all server client unit asan run test clean help

all: server client

server: $(SERVER_BIN)
client: $(CLIENT_BIN)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp $(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(DEFINES) -c $< -o $@

$(SERVER_BIN): $(SERVER_OBJS)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(CLIENT_BIN): $(CLIENT_SRC) $(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

# 单元测试：纯逻辑，不需要启动服务端、不占端口
unit: $(CLIENT_BIN)
	@./$(CLIENT_BIN) unit

# ASan+UBSan 构建：独立目录，避免与普通构建混用
asan:
	$(MAKE) BUILD_DIR=build-asan \
		CXXFLAGS="-std=c++17 -Wall -Wextra -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer" \
		LDFLAGS="-fsanitize=address,undefined" all

# 启动服务端，stdout/stderr 落到 logs/
run: $(SERVER_BIN)
	@mkdir -p $(LOG_DIR)
	./$(SERVER_BIN) $(ARGS) > $(LOG_DIR)/server.log 2>&1

test: all unit
	@sh $(TEST_DIR)/run_tests.sh

clean:
	rm -rf $(BUILD_DIR) build-asan

help:
	@echo "make                  编译服务端与测试客户端"
	@echo "make unit             单元测试（Buffer / FrameCodec，无需服务端）"
	@echo "make asan             ASan+UBSan 构建（build-asan/）"
	@echo "make run ARGS=\"-p 2222\"  启动服务，日志写入 $(LOG_DIR)/server.log"
	@echo "make test             端到端测试"
	@echo "make clean            清理构建产物"
	@echo ""
	@echo "编译期参数（当前值）:"
	@echo "  NET_MAX_BODY_LEN     = $(NET_MAX_BODY_LEN)"
	@echo "  NET_BACKLOG          = $(NET_BACKLOG)"
	@echo "  NET_EVENTS_MAX       = $(NET_EVENTS_MAX)"
	@echo "  NET_READ_BUF_SIZE    = $(NET_READ_BUF_SIZE)"
	@echo "  NET_BUFFER_INIT_SIZE = $(NET_BUFFER_INIT_SIZE)"
	@echo "  NET_LOG_PER_PACKET   = $(NET_LOG_PER_PACKET)"
	@echo "  NET_SEND_HIGH_WATER  = $(NET_SEND_HIGH_WATER)"
	@echo "  NET_MAX_CONNECTIONS  = $(NET_MAX_CONNECTIONS)"
	@echo "  NET_IDLE_TIMEOUT_SEC = $(NET_IDLE_TIMEOUT_SEC)"
	@echo "  NET_TIMER_TICK_SEC   = $(NET_TIMER_TICK_SEC)"
