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
BUILD_DIR_COV := build-cov
SRC_DIR   := src
INC_DIR   := include
TEST_DIR  := test
LOG_DIR   := logs
COVERAGE_MIN ?= 70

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

.PHONY: all server client unit unit-matrix asan config run test test-asan test-overload coverage check clean help

# 测试总超时：服务端挂住时不让 CI/本地 make 永久等待
TEST_TIMEOUT ?= 300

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
	@if command -v timeout >/dev/null 2>&1; then \
		timeout $(TEST_TIMEOUT) sh $(TEST_DIR)/run_tests.sh; \
	else \
		sh $(TEST_DIR)/run_tests.sh; \
	fi

# ASan 闸门必须跑 ASan 构建：普通 build 的日志里永远不会有 sanitizer 字符串。
test-asan: asan
	@ASAN_OPTIONS=detect_leaks=1 ./build-asan/test_client unit
	@if command -v timeout >/dev/null 2>&1; then \
		ASAN_OPTIONS=detect_leaks=1 timeout $(TEST_TIMEOUT) sh $(TEST_DIR)/run_tests.sh build-asan; \
	else \
		ASAN_OPTIONS=detect_leaks=1 sh $(TEST_DIR)/run_tests.sh build-asan; \
	fi

# 过载/背压/停机/日志转义：原先只存在于 test.log 的手工探针，现已脚本化。
test-overload: all
	@if command -v timeout >/dev/null 2>&1; then \
		timeout $(TEST_TIMEOUT) sh $(TEST_DIR)/run_overload.sh $(BUILD_DIR); \
	else \
		sh $(TEST_DIR)/run_overload.sh $(BUILD_DIR); \
	fi

# 覆盖率：-O0 + --coverage 构建，跑单测 + 端到端 + 过载路径，
# 再用 gcov 统计实现层行覆盖率；低于 COVERAGE_MIN（默认 70%）直接失败。
# 单独目录 build-cov，避免与普通/ASan 构建的 .o 混用。
coverage:
	rm -rf $(BUILD_DIR_COV) ./*.gcov
	$(MAKE) BUILD_DIR=$(BUILD_DIR_COV) \
		CXXFLAGS="-std=c++17 -Wall -Wextra -g -O0 --coverage" \
		LDFLAGS="--coverage" all
	./$(BUILD_DIR_COV)/test_client unit
	sh $(TEST_DIR)/run_tests.sh $(BUILD_DIR_COV)
	sh $(TEST_DIR)/run_overload.sh $(BUILD_DIR_COV)
	sh $(TEST_DIR)/check_coverage.sh $(BUILD_DIR_COV) $(COVERAGE_MIN)

check: test test-overload test-asan

# 编译期常量矩阵：MAX_BODY_LEN=65535 时 uint16_t 表达不了 "MAX+1"，
# 边界用例必须显式 SKIP 而不是退化成测 length==0。每次先删目录：make 不跟踪 -D 变化。
unit-matrix:
	@for m in 64 1024 65535; do \
		rm -rf build-max; \
		echo "=== NET_MAX_BODY_LEN=$$m ==="; \
		$(MAKE) --no-print-directory BUILD_DIR=build-max NET_MAX_BODY_LEN=$$m unit || exit 1; \
	done
	@rm -rf build-max

clean:
	rm -rf build build-asan build-prof build-cov build-max

# 放最后：.d 文件在第一次编译后才有，-include 对不存在的文件不报错
-include $(SERVER_OBJS:.o=.d)

help:
	@echo "make                  编译服务端与测试客户端"
	@echo "make unit             单元测试（Buffer / FrameCodec，无需服务端）"
	@echo "make unit-matrix      同一套单测在 MAX_BODY_LEN=64/1024/65535 下各跑一遍"
	@echo "make asan             ASan+UBSan 构建（build-asan/）"
	@echo "make config           打印当前生效配置"
	@echo "make run ARGS=\"--port 2222 --max-conn 100\"   启动服务，日志写入 $(LOG_DIR)/server.log"
	@echo "make test             端到端测试（随机空闲端口，含进程存活/退出码断言）"
	@echo "make test-overload    过载与停机路径（idle/max-conn/high-water/EMFILE/排空）"
	@echo "make test-asan        ASan+UBSan+LSan 下跑单元与端到端"
	@echo "make coverage         行覆盖率（-O0 --coverage，门槛 $(COVERAGE_MIN)%）"
	@echo "make check            test + test-overload + test-asan"
	@echo "make clean            清理构建产物（build/build-asan/build-prof/...）"
	@echo ""
	@echo "编译期常量（改了要重编译，共三个）:"
	@echo "  NET_MAX_BODY_LEN  = $(NET_MAX_BODY_LEN)"
	@echo "  NET_EVENTS_MAX    = $(NET_EVENTS_MAX)"
	@echo "  NET_READ_BUF_SIZE = $(NET_READ_BUF_SIZE)"
	@echo ""
	@echo "运行期参数（不需要重编译，默认值与说明由选项表自己生成，不在这里重复）:"
	@echo "  ./$(SERVER_BIN) --help"
