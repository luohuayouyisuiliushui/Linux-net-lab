# epoll ET reactor server（单线程版）
# 用法:
#   make                 编译服务端与测试客户端
#   make server          只编服务端
#   make client          只编测试客户端
#   make unit            单元测试（Buffer / FrameCodec，不需要服务端）
#   make asan            ASan+UBSan 版本（输出到 build-asan/）
#   make config          打印当前生效配置（编译期常量 + 运行期默认值）
#   make run ARGS="--port 2222 --max-conn 100"   启动并把日志写入 logs/server.log
#   make test            跑端到端测试
#   make clean           清理构建产物
#   make help            显示本帮助
#
# 约定：编译期常量只有三个（改了才需要重编译）；其余参数都是运行期，走命令行。
#   临时覆盖编译期常量：make NET_MAX_BODY_LEN=4096
#   长期覆盖：写进 config.local.mk（见文件末尾说明）

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2
CPPFLAGS += -Iinclude
LDFLAGS  ?=
LDLIBS   += -pthread

# 头文件依赖自动生成（.d 文件）：改一个头只重编真正包含它的 TU。
# 单独成变量而不是塞进 CXXFLAGS：make asan 会整体覆盖 CXXFLAGS，依赖信息不能跟着丢。
DEPFLAGS := -MMD -MP

BUILD_DIR := build
SRC_DIR   := src
INC_DIR   := include
TEST_DIR  := test
LOG_DIR   := logs

# ---- 编译期常量（只有这三个；其余全部是运行期参数）----
NET_MAX_BODY_LEN  ?= 1024
NET_EVENTS_MAX    ?= 64
NET_READ_BUF_SIZE ?= 4096

# 本地覆盖文件（可选，建议 gitignore）。必须放在 DEFINES 之前：
# DEFINES 用 := 立即展开，放在 include 之后会把覆盖值吃掉。
#   NET_MAX_BODY_LEN := 4096
#   EXTRA_DEFINES    += -DNET_SOMETHING=1
EXTRA_DEFINES :=
-include config.local.mk

DEFINES := \
	-DNET_MAX_BODY_LEN=$(NET_MAX_BODY_LEN) \
	-DNET_EVENTS_MAX=$(NET_EVENTS_MAX) \
	-DNET_READ_BUF_SIZE=$(NET_READ_BUF_SIZE)

CPPFLAGS += $(EXTRA_DEFINES)

# ---- 目标文件 ----
SERVER_SRCS := $(wildcard $(SRC_DIR)/*.cpp)
SERVER_OBJS := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SERVER_SRCS))
SERVER_BIN  := $(BUILD_DIR)/epoll_server

CLIENT_SRC := $(TEST_DIR)/test_client.cpp
CLIENT_BIN := $(BUILD_DIR)/test_client

HEADERS := $(wildcard $(INC_DIR)/*.hpp)

.PHONY: all server client unit asan config run test clean help

all: server client

server: $(SERVER_BIN)
client: $(CLIENT_BIN)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

# 依赖来自 .d 文件（DEPFLAGS），不再把所有头都列为前置条件
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(DEFINES) $(DEPFLAGS) -c $< -o $@

$(SERVER_BIN): $(SERVER_OBJS)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(CLIENT_BIN): $(CLIENT_SRC) $(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(DEFINES) $(LDFLAGS) $< -o $@ $(LDLIBS)

# 单元测试：纯逻辑，不需要启动服务端、不占端口
unit: $(CLIENT_BIN)
	@./$(CLIENT_BIN) unit

# ASan+UBSan 构建：独立目录，避免与普通构建混用
asan:
	$(MAKE) BUILD_DIR=build-asan \
		CXXFLAGS="-std=c++17 -Wall -Wextra -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer" \
		LDFLAGS="-fsanitize=address,undefined" all

# 打印当前生效配置：编译期常量 + 运行期默认值，压测调参前先看这个
config: $(SERVER_BIN)
	@./$(SERVER_BIN) --dump-config

# 启动服务端，stdout/stderr 落到 logs/
run: $(SERVER_BIN)
	@mkdir -p $(LOG_DIR)
	./$(SERVER_BIN) $(ARGS) > $(LOG_DIR)/server.log 2>&1

test: all unit
	@sh $(TEST_DIR)/run_tests.sh

clean:
	rm -rf $(BUILD_DIR) build-asan

# 放最后：.d 文件在第一次编译后才有，-include 对不存在的文件不报错
-include $(SERVER_OBJS:.o=.d)

help:
	@echo "make                  编译服务端与测试客户端"
	@echo "make unit             单元测试（Buffer / FrameCodec，无需服务端）"
	@echo "make asan             ASan+UBSan 构建（build-asan/）"
	@echo "make config           打印当前生效配置"
	@echo "make run ARGS=\"--port 2222 --max-conn 100\"   启动服务，日志写入 $(LOG_DIR)/server.log"
	@echo "make test             端到端测试"
	@echo "make clean            清理构建产物"
	@echo ""
	@echo "编译期常量（改了要重编译，共三个）:"
	@echo "  NET_MAX_BODY_LEN  = $(NET_MAX_BODY_LEN)"
	@echo "  NET_EVENTS_MAX    = $(NET_EVENTS_MAX)"
	@echo "  NET_READ_BUF_SIZE = $(NET_READ_BUF_SIZE)"
	@echo ""
	@echo "运行期参数（不需要重编译，默认值与说明由选项表自己生成，不在这里重复）:"
	@echo "  ./$(SERVER_BIN) --help"
