## 一、GCC分步编译产物观察
1. **`.i` 文件（预处理）**：体积比原 `.c` 大很多，因为展开了所有 `#include` 头文件和 `#define` 宏。
2. **`.s` 文件（汇编）**：人类可读的汇编指令文本，与 CPU 架构相关。
3. **`.o` 文件（目标文件）**：二进制机器码，但外部符号（如 `printf`）尚未解析，不可独立执行。
4. **命令**：`gcc -E`（.i）、`gcc -S`（.s）、`gcc -c`（.o）。

## 二、CMake Debug vs Release 构建对比
- **Debug 模式（`-DCMAKE_BUILD_TYPE=Debug`）**
  - 编译选项：`-g`（生成调试符号）。
  - `.o` 体积更大，包含 `.debug_info`、`.debug_line` 等调试段（可用 `readelf -S` 查看）。
  - 可执行文件体积较大，适合 GDB 断点调试。

- **Release 模式（`-DCMAKE_BUILD_TYPE=Release`）**
  - 编译选项：`-O3 -DNDEBUG`（极致优化 + 禁用断言）。 （release版的可执行文件通常更小（因为去掉了调试段），但 -O3 优化可能因内联/展开导致代码段膨胀。其体积不一定永远小于 Debug 版，速度与体积是 trade-off）
  - `.o` 体积更小，无调试段信息。
  - 可执行文件经过优化（代码内联、重排），体积更小且运行更快。

### 结论
- CMake里debug版的.o(.c.o)文件体积更大，因为他有调试段信息（由-g选项生成的）
- release版的可知性文件一般更小，因为不带调试符号（使用 readelf 并用grep过滤查看debug的信息查看可执行文件输出为空（debug有内容））、优化了代码（-o3）
- 如果是使用cmake -S . -B build -DCMAKE_BUILD_TYPE=Release构建的，那以此生成的可执行文件和Debug版的一样都有符号表，使用file查看他们的可执行文件都会提示not stripped
- 使用strip命令对release和debug的可执行文件剥离符号表 strip 可执行文件位置