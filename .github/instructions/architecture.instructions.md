---
applyTo: "**"
---

# 架构说明

## 目标与进程模型

仓库包含四个可执行文件和四个静态库：

- `rts-tools`：主程序，负责串口 / RTT 收发、日志与高亮、解包与组包、Flasher 烧录、
  Watcher 在线变量监视、Mapper 构建内存分析，并把勾选曲线的采样点通过本地管道送出。
- `Flasher_cli`：Flasher 命令行版，供脚本或外部工具完成烧录/擦除/校验，不链接 Qt。
- `mapper_cli`：Mapper 命令行版，供脚本或 VS Code 插件等外部工具调用，不链接 Qt。
- `rts-plot`：独立曲线查看器进程。解包面板的每一行（组）对应一个 `rts-plot` 进程，
  进程隔离使单个图表崩溃不影响串口接收、日志和解包。
- `rts-common`（静态库）：可执行文件共用的管道协议、端点清单、JSON 存储、路径、
  翻译、J-Link 设备列表与路径查找。
- `rts-watcher`（静态库）：Watcher 在线监视的非界面逻辑（ELF/DWARF 符号与变量解析等），
  便于单元测试直接链接；探针与 GDB Server 管理复用 `rts-flasher-cli`。
- `rts-flasher-cli`（静态库）：Flasher 的纯标准 C++ 烧录核心（固件/FLM 解析、GDB 远程协议、
  探针服务器与外部进程管理、烧录算法执行），界面版、`Flasher_cli` 与单元测试共用，
  不依赖 Qt。
- `rts-mapper-cli`（静态库）：Mapper 的纯标准 C++ 解析/统计核心，
  界面版、`mapper_cli` 与单元测试共用，不依赖 Qt。

## 目录与模块

| 路径 | 职责 |
| --- | --- |
| `app/` | `main.cpp` 入口；`SerialPanel` 主界面（串口/RTT、收发、定时发送、设置备份、AI Skills 提示词、语言切换）；`RttSession` 通过 J-Link / OpenOCD 提供 RTT socket；`ReceiveLogView` 日志显示与高亮；`LogFile` 接收内容落盘；`UpdateChecker` 与 `UpdateDialog` 检查更新 |
| `unpack/` | 解包：`csvparser` 文本 CSV 行；`protocolparser` 二进制帧定义、切帧、校验、位分组与组包；`unpackconfig` 配置模型与 JSON；`UnpackPanel` 面板与曲线同步；`UnpackRowList` 行列表控件；`protocol*`/`*dialog` 编辑对话框 |
| `pack/` | 组包发送：`PackConfig`/`PackFormat`/`PackRow` 配置模型与 JSON；`PackPanel` 发送列表、格式管理、连续发送与结束符 |
| `highlight/` | 接收日志高亮规则模型与编辑对话框 |
| `flasher/` | Flasher：`flasherpanel` 烧录界面；`flasherrunner` 后台线程适配层（调用 `FlasherCli::runFlash()`）；`cli/` 为纯标准 C++ 核心：`flasher` 全流程编排、`flashalgo` 算法执行、`firmwareimage`/`elf32`/`flmfile` 固件与算法解析、`gdbremoteprobe`/`probeserver`/`probe`/`process` GDB 远程协议、探针与进程管理、`main.cpp` 命令行入口 |
| `watcher/` | Watcher：`watcherpanel` 在线变量监视界面；`watcherselectdialog` 符号选择弹窗；`watcher` 符号取值/格式化与监视线程；`dwarf` DWARF 变量类型与源文件行号解析；`elf32` 符号解析 |
| `mapper/` | Mapper：`cli/` 为纯标准 C++ 的 ELF/AXF、DWARF、GNU ld / Keil armlink MAP 解析核心（界面版与命令行版共用）；`mapperpanel` 界面调用该核心，提供 Memory Layout 与 By File 两种视图及表头排序 |
| `common/` | 共享基础设施：`plotprotocol` 帧编解码与拆帧；`plotendpoints` 端点清单 JSON；`plotpaths` 可执行文件与数据目录；`jsonstore` 统一 JSON 读写与设置导入导出；`translation` 界面语言；`dialog` 独立顶层对话框基类（拖动/缩放不影响主界面）；`jlinkdevicelist` / `jlinkpaths` J-Link 支持 |
| `plot/server/` | 主程序侧：`PlotServer` 管理每条管道的服务端、系列、热数据与重连补发；`PlotLauncher` 拉起和回收 `rts-plot` 进程 |
| `plot/viewer/` | 曲线查看器：`PlotClient` 连接与协议处理；`SampleTable` 采样存储；`PlotCanvas` 绘图；`PlotWindow` 窗口与侧栏；`EndpointDialog` 手动选择端点 |
| `resources/` | 图标、Windows 资源模板、`rts-tools_zh_CN.ts` / `rts-plot_zh_CN.ts` |
| `resources/desktop/` | Linux 桌面入口 `.desktop` |
| `tools/` | 开发脚本（如 `make_icons.py` 生成图标） |
| `tests/` | Qt Test 单元与集成测试（见 [development.instructions.md](./development.instructions.md)） |

## 主要数据流

### 接收与解包

1. `SerialPanel` 从当前数据源（`QSerialPort` 或 `RttSession` 提供的 socket）读取字节，
   经 `processReceived()` 统一分发到日志文件、接收日志视图与 `UnpackPanel::feed()`。
2. `UnpackPanel` 缓冲并按行/帧交给每个分组对应的解析器：
   - CSV 组：按分隔符切分文本行；
   - 协议组：按 `ProtoField` 布局切帧、校验并解码，带位分组的字段额外产生位分组数值。
3. 解析结果写入行列表的值；数字列或位分组若勾选了曲线，采样点通过 `PlotServer::append()`
   进入对应分组（管道）。
4. `PlotServer` 为每个分组分配系列号与采样序号，维护最近约 60 s 热数据用于客户端重连补发；
   同时由 `PlotLauncher` 确保对应的 `rts-plot` 进程存在。

### 曲线查看

- 分组 key 对应一条本地管道（`QLocalServer` / `QLocalSocket`）和一个图表窗口。
- 解包面板与 Watcher 面板共用一个 `PlotServer` / `PlotLauncher`，各自用
  `syncSeriesFor(owner, ...)` 维护分组，端点清单统一由该 `PlotServer` 写出。
- 协议定义在 `common/plotprotocol.h`：帧格式 `[u32 payloadLen][u8 type][payload]`，
  payload 使用 `QDataStream` 大端序列化；当前 `kVersion = 2`。
- 消息覆盖握手（`Hello`/`HelloAck`）、元数据（`LinkMeta`/`SeriesInfo`/`SeriesRemoved`）、
  采样（`Samples`）、重同步（`Resync`/`ResyncData`）、心跳（`Heartbeat`）与颜色回传（`SeriesColor`）。
- 双方每 2 s 发心跳，15 s 未收到任何数据判定失联；`PlotClient` 重连后请求 `ts >= fromMs`
  的补发，`PlotServer` 从热数据中返回。
- 端点清单写入 `<数据目录>/run/plot-endpoints.json`（`common/plotendpoints.*`），
  `rts-plot` 读取后连接；用户在曲线窗口修改颜色会回传主程序并保存。

### 发送与组包

- `SerialPanel` 收集发送区内容；`PackPanel` / `PackConfig` 提供可复用组包格式与待发送记录。
- `buildPayload()` 根据格式（文本、Hex 或 `ProtoField` 布局）生成字节并追加结束符，
  经 `sendBytes()` 写入串口或 RTT；回环模式下同时进入接收路径。
- 周期发送由定时器驱动，发送区状态延迟落盘。

### RTT 与 Flasher

- `RttSession` 启动 J-Link（`JLinkExe`）或 OpenOCD（DAPLink）进程并连接其本地 RTT 端口，
  成功后把 socket 作为与串口一致的 `QIODevice` 使用；OpenOCD 路径与命令行参数来自
  `FlasherCli::ProbeServer`。
- `FlasherPanel` 只负责输入校验与状态显示，`FlasherRunner` 在独立线程调用纯标准 C++ 的
  `FlasherCli::runFlash()`；`Flasher_cli` 命令行版也调用同一核心。核心解析固件
  （`firmwareimage`/`elf32`）与 FLM 算法（`flmfile`），通过 `GdbRemoteProbe` 与探针/
  OpenOCD 交互，由 `FlashAlgo` 在目标 RAM 中加载并运行烧录算法；J-Link 自带下载走
  J-Link Commander。

### Watcher

- `WatcherPanel` 加载 `.elf`/`.axf` 的符号表（`elf32` 解析 `st_info`/大小，过滤出可读取的
  数据符号），并通过 `dwarf` 解析 `.debug_info`/`.debug_abbrev`/`.debug_str` 得到变量类型
  （typedef、volatile/const、数组维度、结构体成员、有符号/无符号/浮点/char 等）：
  默认格式和数值画曲线判断按类型自动选择（字符数组默认字符串、数值标量默认十进制、
  结构体/数组/指针默认十六进制）。完整符号表放在 `WatcherSelectDialog` 弹窗中，用 QTreeWidget
  树形显示（+ / - 表示折叠与展开）并支持按名称筛选；结构体/数组分组行带三态选择框（勾选会选中其全部
  子符号，部分选中显示半选），指针行自身可选择并可展开解引用；子行按偏移/元素大小计算地址与类型并
  支持多层嵌套；指针值无效时会回退到 ELF 初始指针内容。主界面只显示已勾选的符号（完整路径）及实时值，可分别修改格式、
  勾选刷新、预选曲线并设置刷新周期；选择弹窗只负责预选要显示的行，只有主表勾选“刷新”的符号才会
  从目标周期读取并更新值。主表支持右键菜单删除已选符号（可多选）。Plot 列也是预选，点击“绘图”按钮后才真正创建曲线并开始送采样数据；
  绘图期间锁定曲线选择（以及已绘制条目的刷新和格式），关闭曲线窗口后解锁。选中状态、刷新状态与
  曲线预选按稳定路径 key 持久化。
  DWARF 变量定义只带 `DW_AT_specification` 时会从声明 DIE 继承名称和类型，保证按地址也能匹配到类型。
- 连接时 `WatcherWorker` 在独立线程启动 `FlasherCli::ProbeServer`（J-Link 带 `-nohalt`，DAPLink 走
  OpenOCD），`FlasherCli::GdbRemoteProbe` attach 后让目标继续运行，按周期读取选中符号地址的内存并回传；
  断开时只 detach，不打断目标程序。连接后还会读取 ELF 原地加载段开头与目标 flash 比较，
  不一致时在状态栏提示 ELF 与目标固件不匹配，避免把另一份固件的内存误显示为当前符号值。
- 数值格式（十进制/二进制/十六进制）且类型为标量/枚举、不超过 8 字节的符号可勾选曲线，
  采样点写入共享的 `PlotServer` 的 `watcher` 分组，由 `rts-plot` 绘制。配置保存在
  `<数据目录>/settings/watcher.json`。没有 DWARF 调试信息时退回按符号大小判断。

### Mapper

- `MapperPanel` 接收 ELF 与 MAP 文件路径，配置保存在
  `<数据目录>/settings/mapper.json`。界面通过 `rts-mapper-cli` 静态库直接调用
  `MapperCli::analyze()`，与 `mapper_cli` 命令行版共用同一套纯 C++ 解析核心。
- `MapperCli::analyze()` 解析 ELF 的节表、符号表和 `PT_LOAD` 程序头，过滤非 `SHF_ALLOC` 节、
  `STT_SECTION`/`STT_FILE` 与 ARM `$` 映射符号，并按节属性划分 Text/Data/BSS
  （不可写节归 Text，可写 NOBITS 归 BSS，其余可写节归 Data）；Thumb 函数符号地址会清除 bit0。
- `MapperCli::parseMap()` 同时支持两种常见链接器 MAP：
  - GNU ld：`Memory Configuration`（区域名、起始、长度、属性）、输入节到目标文件的范围映射
    （含换行写法的长节名与 `(size before relaxing)` 后缀）、输出节的 `load address`
    以及符号行；
  - Keil / armlink：`Memory Map of the image` 中的 `Execution Region` 与输入节行
    （含 `Exec Addr / Load Addr / Size / Type / Attr / Idx / E / Section Name / Object` 列），
    以及 `Image Symbol Table` 的符号行（带大小与 `Object(Section)`，会去掉节名后缀）。
  有初始值的节（如 `.data`）从 ELF `PT_LOAD` 的 `p_paddr` 或 MAP 的加载地址得到 LMA：
  执行地址仍计入 RAM 区域，初始值镜像大小同时计入 LMA 所在的 FLASH 区域，
  并在 Memory Layout 中以同名节行显示其加载镜像。
  没有 MAP 或没有内存配置时根据 ELF 节范围推断 `FLASH`/`RAM` 区域（含 `.data` 的加载镜像范围）；
  map 覆盖不到的节归入 `Other`。
- 符号按地址落入的 map 输入节归属目标文件；map 未提供归属时，回退用 `dwarf` 解析
  `.debug_line` 行号表（代码地址）与 `.debug_info` 变量地址/`DW_AT_decl_file`（数据/BSS）
  归属到源文件，因此没有 MAP 的调试版 AXF/ELF 也能按源文件统计。
  ELF 无符号表时回退使用 map 符号行（大小未知，Keil MAP 会带大小）。
  按文件汇总的 Text/Data/BSS 按符号大小累加，未知归属的文件显示为 `(unknown)`。
  没有 MAP 或 MAP 无内存配置时，推断区域的长度取已用范围（显示为 100% 使用），不代表真实容量。
- 视图一 **Memory Layout** 是 `区域 → 节 → 符号` 三层树，区域行显示使用率进度条与
  Size/Used/Free，符号行可勾选并在状态栏汇总数量和大小；视图二 **By File** 按目标文件
  显示 Text/Data/BSS，展开可看该文件下的符号。两个视图都支持点击表头排序，`By File`
  默认按文件名升序，按 Text/Data/BSS 列可排序。

### AI Skills

- `resources/skills/rts-flasher-skill/SKILL.md` 与
  `resources/skills/mapper_cli-skill/SKILL.md` 是随主程序嵌入的资源
  （`:/skills/rts-flasher-skill/SKILL.md`、`:/skills/mapper_cli-skill/SKILL.md`），
  指导外部 AI 客户端直接调用命令行工具。
- Flasher Skill 说明 `Flasher_cli` 的 program/erase/verify 命令、参数、日志与退出码，
  要求首次硬件操作先询问仿真器类型与 J-Link 芯片型号、无需额外确认写操作、编程后校验。
- Mapper Skill 说明 `mapper_cli` 的 JSON 输出、文本视图、ELF/MAP 输入和缺少 MAP 的告警处理。
- 主界面 Help 页的 `Skills` 按钮调用 `flasherCliExecutablePath()` /
  `mapperExecutablePath()` 找到与主程序同目录（或 PATH）的 `Flasher_cli` 与
  `mapper_cli`，把 Skill 中的 `{{FLASHER_CLI_EXECUTABLE}}` 与
  `{{RTS_MAPPER_EXECUTABLE}}` 替换成实际绝对路径后，连同提示词一起复制到剪贴板并显示，
  让 AI 客户端只安装 `rts-flasher-skill` 与 `mapper_cli-skill` 两个 Skill。
- 安装时分别复制到 `share/rts-tools/skills/rts-flasher-skill/` 与
  `share/rts-tools/skills/mapper_cli-skill/`（替换为安装路径下的 CLI 可执行文件路径）。

## 未参与构建的目录

`plot/` 根目录下还保留着一组旧版实现文件，当前 `CMakeLists.txt` 并未引用它们，实际构建只使用
`plot/server/` 与 `plot/viewer/`。修改界面或协议前先确认 `CMakeLists.txt` 中实际编译的是哪一份
实现，避免改到未被构建的文件。

## 配置与运行数据

数据目录由 `appDataDir()`（`common/plotpaths.h`）决定：默认为可执行文件所在目录；当目录不可写
或运行在 AppImage 中时，退回系统用户数据目录下的 `rts-tools`。

- `<数据目录>/settings/*.json`、`*.csv`：界面配置、解包/组包格式、高亮规则、语言等。
- `<数据目录>/run/plot-endpoints.json`：主程序写给 `rts-plot` 的端点清单。
- `<数据目录>/logs/`：串口接收自动落盘日志，文件名按端口与时间生成。

## 扩展位置提示

- 新协议字段类型 / 转换方式 / 校验算法：修改 `unpack/protocolparser.*`，同步更新
  `unpack/protocoldialog.*`、`pack/` 的逆操作与 `tests/test_protocolparser.cpp`。
- 新曲线消息或字段：修改 `common/plotprotocol.*` 的编解码，并在 `plot/server/plotserver.cpp`、
  `plot/viewer/plotclient.cpp` 与 `tests/test_plotprotocol.cpp` 同步处理。
- 新界面配置项：在所属模块的配置模型中添加字段，使用 `JsonStore` 持久化，并检查
  `tests/test_unpackconfig.cpp` 等现有配置测试的覆盖。
