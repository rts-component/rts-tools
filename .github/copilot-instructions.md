# 仓库 AI 助手指令

本文件是 GitHub Copilot 等 AI 编程助手在本仓库工作时的仓库级说明。更详细的背景、架构
与约定放在 [`.github/instructions/`](./instructions/) 目录中（带 `applyTo` 路径匹配规则）；
开始改动前请先阅读相关文档。

## 项目速览

`rts-tools` 是基于 C++17 与 Qt 6 的串口调试与曲线查看工具集，构建出主程序、曲线查看器和两个命令行工具：

- `rts-tools`：串口 / RTT 收发、接收日志与高亮、文本 CSV 与二进制协议解包、组包发送、
  Flasher 烧录、Watcher 在线变量监视、Mapper（ELF + MAP 内存占用分析）、
  曲线数据出口。
- `rts-plot`：独立进程的曲线查看器。解包面板中的每一行对应一个独立图表进程，
  通过本地管道接收采样数据，单个图表崩溃不影响主程序。
- `mapper_cli`：Mapper 命令行版，不依赖 Qt。
- `Flasher_cli`：Flasher 烧录命令行版，不依赖 Qt。
- `resources/skills/rts-flasher-skill/SKILL.md` 与
  `resources/skills/mapper_cli-skill/SKILL.md`：随主程序嵌入 Help 页 Skills 提示词的两个
  AI Skill，分别指导外部 AI 客户端直接调用 `Flasher_cli` 与 `mapper_cli`。

公共代码拆成静态库 `rts-common` 与非界面逻辑库 `rts-watcher`（Watcher 监视）；
纯标准 C++ 核心库 `rts-flasher-cli`（Flasher）与 `rts-mapper-cli`（Mapper）
由界面版和命令行版共用，不依赖 Qt；单元测试在 `tests/`。

## 常用命令

```sh
# 配置与构建（依赖 CMake >= 3.19、Qt >= 6.5，含 SerialPort）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build

# 运行全部测试
ctest --test-dir build --output-on-failure

# 只跑相关测试（例如）
ctest --test-dir build -R test_protocolparser --output-on-failure

# 无界面环境运行需要窗口的测试
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure

# 提取界面文字到 .ts
cmake --build build --target update_translations

# 打包（Linux 生成 deb）
cmake --build build --target package
```

`build/` 是生成目录，已被 `.gitignore` 忽略，不要提交其中的产物。

## AI 文档

- [`instructions/architecture.instructions.md`](./instructions/architecture.instructions.md)：模块划分、数据流、曲线管道协议与持久化。
- [`instructions/development.instructions.md`](./instructions/development.instructions.md)：构建、测试、翻译、打包、运行数据目录与改动检查清单。
- [`instructions/conventions.instructions.md`](./instructions/conventions.instructions.md)：编码风格、国际化、协议兼容、线程与测试约定。

## 修改准则

- 遵循现有 C++17 / Qt 风格：中文注释解释「为什么」，界面源文字用英文并通过 `tr()` 翻译。
- 新增源文件必须同步更新 `CMakeLists.txt`（以及 `tests/CMakeLists.txt` 中显式的源文件列表）；
  纯逻辑代码优先放入 `rts-common` / `rts-watcher` / `rts-flasher-cli` / `rts-mapper-cli` 或独立无界面类，以便单元测试。
- 任何 JSON 配置读写使用 `common/jsonstore.h`（`QSaveFile` 原子写入），路径经
  `common/plotpaths.h` 的数据目录获取，不要硬编码绝对路径。
- 修改 `common/plotprotocol.*` 时同步更新生产者 `plot/server/`、消费者 `plot/viewer/` 与
  `tests/test_plotprotocol.cpp`；不兼容的协议变更需提升 `PlotProtocol::kVersion`。
- 修改协议字段类型、校验算法、解包或组包逻辑时，同时检查 `unpack/`、`pack/` 与相关测试。
- 界面文字变更后更新 `resources/rts-tools_zh_CN.ts` / `resources/rts-plot_zh_CN.ts`。
- 只做与任务相关的改动；完成后运行覆盖改动的最小测试集，必要时再跑完整测试。
