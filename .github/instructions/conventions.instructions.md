---
applyTo: "**"
---

# 编码与工程约定

## 语言与风格

- C++17 + Qt 6，沿用现有命名：类用 PascalCase，成员 `m_` 前缀，局部变量 camelCase，
  常量或协议常量按文件既有风格使用 `inline constexpr`。
- 代码注释使用中文，重点解释「为什么」以及边界条件、协议含义；避免复述代码本身。
- 头文件使用 `#ifndef` / `#define` / `#endif` 保护，路径引用相对仓库根（如
  `#include "common/plotprotocol.h"`），由 CMake 的 include 目录提供。
- 保持警告干净：MSVC `/W4`，其它平台 `-Wall -Wextra`。

## 分层与可测试性

- 纯逻辑（解析、校验、编解码、配置模型、协议执行）与 Qt Widgets 分离，放入
  `rts-common`、`rts-watcher`、`rts-flasher-cli`、`rts-analyzer-cli` 或独立无界面类，便于单元测试直接链接。
  `rts-flasher-cli` 与 `rts-analyzer-cli` 是纯标准 C++ 核心，不能引入 Qt 头文件或链接 Qt 库。
- UI 类（`SerialPanel`、`UnpackPanel`、`PackPanel`、`FlasherPanel`、`WatcherPanel`、
  `ArmMemoryAnalyzerPanel`、`PlotWindow` 等）只负责输入校验、状态展示和调度。
- 共用能力优先放入 `common/`，不要在 `app/` 与 `plot/` 中重复实现。

## 错误处理与提示

- 不可恢复或用户可见的错误返回 `bool` 并通过 `QString *error` / `QString *message` 给出原因，
  由界面用 `QMessageBox` 展示；底层不要直接弹窗。纯标准 C++ 核心使用 `std::string *error` /
  `std::string *message`。
- 落盘失败等非致命问题用 `qWarning()` 记录上下文，遵循 `JsonStore::write()` 的既有约定。
- 字符串字面量优先 `QStringLiteral`；跨平台可执行文件名等使用 `common/plotpaths.h` 中的辅助函数。

## 持久化与路径

- 所有 JSON 配置读写走 `common/jsonstore.h`：写入使用 `QSaveFile` 原子替换并自动建目录；
  设置导入只接受不带路径的 `.json` / `.csv` 文件名并校验 JSON 合法性。
- 数据目录一律通过 `appDataDir()` 获取，子目录为 `settings/`、`logs/`、`run/`；
  不要假设安装目录或当前工作目录可写。
- 配置结构新增字段时保持向后兼容，旧文件缺失字段使用合理默认值。

## 曲线协议兼容性

- `common/plotprotocol.*` 是 `rts-tools` 与 `rts-plot` 的唯一协议定义，两端必须同步修改。
- 帧长上限与心跳/失联超时等常量集中在协议头文件，不要在两端各自复制魔数。
- 不兼容的格式或语义变更需提升 `PlotProtocol::kVersion`，并处理握手版本不一致的情况。
- 协议或端点清单发生变化时更新 `tests/test_plotprotocol.cpp`、`tests/test_plotroundtrip.cpp`
  及 `.github/instructions/architecture.instructions.md`。

## 线程与资源

- 界面操作只在主线程；Flasher 等耗时任务放到 `FlasherRunner` 所在的工作线程，调用纯标准 C++ 的
  `FlasherCli::runFlash()`，通过信号槽跨线程传递，不要把 QWidget 传进工作线程。
- 外部进程（J-Link、OpenOCD）在核心中由 `FlasherCli::Process` 管理，退出/析构时确保断开并回收，
  Windows 下使用无窗口标志避免控制台弹窗；RTT 与 J-Link 设备列表界面侧仍可使用 `QProcess`。
- 定时器、socket、进程与文件句柄随所属对象析构清理，避免泄漏和悬空连接。

## 界面与国际化

- 界面源文字用英文并包裹 `tr()`；用户可见文本不要硬编码中文。中文翻译在
  `resources/rts-tools_zh_CN.ts` / `resources/rts-plot_zh_CN.ts`。
- 每个顶层界面实现 `changeEvent()` 与 `retranslateUi()`，切换语言后立即刷新全部文本。
- 样式尽量沿用现有样式表、图标资源和控件布局模式，保持与主界面一致的视觉观感。

## 测试约定

- 新行为优先在现有测试文件中补充聚焦用例（`tests/test_*.cpp`），只覆盖本次引入或修复的
  行为及其边界情况。
- 测试不依赖网络或真实硬件：外部探针、服务端用假实现或本机测试服务端替代。
- 需要 `QApplication` 的测试在 `tests/CMakeLists.txt` 中设置 `QT_QPA_PLATFORM=offscreen`；
  纯逻辑测试不创建窗口。
