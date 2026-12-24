# rts-tools

[![build](https://github.com/rts-component/rts-tools/actions/workflows/build.yml/badge.svg)](https://github.com/rts-component/rts-tools/actions/workflows/build.yml)

![rts-tools 功能演示](resources/images/rts-tools-intro.gif)

串口调试与曲线查看工具集，包含以下可执行文件：

- **`rts-tools`** — 串口收发 + 解包：把接收到的数据解析成数据列，支持文本 CSV 行和
  二进制协议帧（帧头/ID/长度/数据/校验），支持分组、高亮规则和曲线勾选；另含 Flasher 烧录、
  Watcher 在线变量监视（J-Link / DAPLink，加载 ELF/AXF 符号与 DWARF 类型，以树形
  展开结构体成员/数组元素/指针目标并按周期刷新变量值/画曲线）和 Mapper
  （加载 ELF/AXF 与 GNU ld / Keil armlink MAP，按内存布局查看 FLASH/RAM 使用率、
  含 `.data` 初始值镜像的 FLASH 占用、
  节与符号地址/大小，或按目标文件/源文件汇总 text/data/bss 占用，支持点击表头排序；
  没有 MAP 时可用 AXF/ELF 内的 DWARF 调试信息归属源文件，并从节范围推断内存区域）。
- **`rts-plot`** — 曲线查看器。每个勾选的"组"由 `rts-tools` 拉起一个独立进程，通过本地
  套接字接收采样数据；独立的进程边界保证单个图表崩溃不影响主程序。
- **`Flasher_cli`** — Flasher 烧录的命令行版，与界面版共用纯标准 C++ 的烧录核心
  `rts-flasher-cli`，不依赖 Qt。支持 `.bin` / `.hex` / `.elf` / `.axf`、Keil FLM 算法、
  J-Link 与 DAPLink（OpenOCD），以及 J-Link 自带下载（`--jlink-commander`）：

  ```sh
  Flasher_cli --firmware firmware.bin --flm stm32f1xx_1024.FLM --device STM32F103C8 program
  Flasher_cli --operation erase --flm stm32f1xx_1024.FLM --device STM32F103C8 --probe jlink
  Flasher_cli --firmware firmware.hex --probe daplink verify
  ```

  完整参数见 `Flasher_cli --help`。
- **`mapper_cli`** — Mapper 的命令行版，与界面版共用同一套纯标准 C++
  解析核心、不依赖 Qt，默认输出 JSON（供 VS Code 插件等外部工具解析），也可输出文本摘要：

  ```sh
  mapper_cli --elf firmware.elf --map firmware.map
  mapper_cli firmware.elf firmware.map --format text --view files
  ```

  JSON 包含 `regions`（内存区域及 `.data` 初始值镜像占用）、`sections`、`symbols`、
  `files`（按目标文件/源文件汇总 text/data/bss）和 `summary`/`warnings`。
- **AI Skills** — `resources/skills/rts-flasher-skill` 与
  `resources/skills/mapper_cli-skill` 提供可直接安装到 AI 客户端的 Skill，分别指导 AI
  直接调用 `Flasher_cli` 与 `mapper_cli` 完成烧录、擦除、校验和 ELF/MAP 分析（首次硬件
  操作先询问仿真器类型和 J-Link 芯片型号；默认读写，无需额外确认）。主界面 Help 页的
  **Skills** 按钮会生成包含本机这两个 CLI 路径和内置 `SKILL.md` 内容的提示词，点击后自动
  复制并显示，可直接粘贴给 AI 助手安装 Skill。

## 目录结构

```
app/        主程序入口与主窗口（串口收发、接收日志）
.github/    CI 工作流与 AI 助手说明（入口见 .github/copilot-instructions.md）
unpack/     解包：CSV 文本与二进制协议帧的解析、分组与数据面板
pack/       组包：可保存的发送列表，支持文本 / Hex / 协议帧打包、结束符和连续发送
mapper/   Mapper：ELF/AXF + GNU ld / Keil MAP / DWARF 解析、内存布局与按文件大小统计
mapper/cli/  Mapper 纯标准 C++ 解析核心（界面版与命令行版共用）
flasher/    Flasher 界面（flasherpanel / flasherrunner）
flasher/cli/  Flasher 纯标准 C++ 烧录核心与命令行入口（界面版与 Flasher_cli 共用，不依赖 Qt）
watcher/    Watcher 在线变量监视界面、符号选择弹窗与 ELF/DWARF 符号解析
highlight/  接收日志的高亮规则
common/     rts-tools 与 rts-plot 共用：本地管道协议、端点清单、数据目录（静态库 rts-common）
plot/server/  主程序侧：曲线数据出口（PlotServer）与图表进程管理（PlotLauncher）
plot/viewer/  rts-plot：连接、数据表与绘图窗口
resources/  图标、Windows 资源模板、翻译、随程序嵌入 Help 提示词的 AI Skill（resources/skills/rts-flasher-skill 与 resources/skills/mapper_cli-skill）
tools/      开发脚本（如 make_icons.py 生成图标）
resources/desktop/  Linux 桌面入口
```

## 构建

依赖 CMake ≥ 3.19 和 Qt ≥ 6.5（Core、Widgets、SerialPort、Network、LinguistTools）：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Linux 上打包 Qt 运行时需要构建机额外安装 `patchelf`。

## 翻译

界面文字用 `tr()`，中文翻译在 `resources/rts-tools_zh_CN.ts` 与 `resources/rts-plot_zh_CN.ts`，
构建时编译进可执行文件，按系统语言自动选择。新增/修改界面文字后：

```sh
cmake --build build --target update_translations   # 提取新文字到 .ts（用 Qt Linguist 翻译）
```

## 测试

```sh
ctest --test-dir build --output-on-failure          # 曲线协议、解包/组包、Flasher/Watcher、ELF/MAP 分析等单元与集成测试
```

## 打包

```sh
cmake --build build --target package
```

产物为 deb 包，安装到 `/opt/rts-tools`，Qt 库和插件一并部署，目标机器无需另装 Qt。

## 致谢

界面风格参考了 [jooiee.com](https://jooiee.com) 的 **JCom** 软件：整体布局、配色和控件
观感都从它那里获得启发。本项目只借鉴设计思路，代码、样式表和图标全部自行实现，未使用
该软件的源码或素材，与作者亦无隶属或背书关系。

## 许可证

本项目源代码以 **MIT License** 发布，全文见 [LICENSE](./LICENSE)。

发布的二进制包中随附的 Qt 库仍为 **LGPLv3**，详见
[THIRD-PARTY-NOTICES.md](./THIRD-PARTY-NOTICES.md)。
