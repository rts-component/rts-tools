---
applyTo: "**"
---

# 开发与验证

## 环境要求

- CMake >= 3.19，C++17 编译器。
- Qt >= 6.5：Core、Widgets、SerialPort、Network、LinguistTools，测试还需 Qt Test。
- Linux 打包 deb 时需要构建机安装 `patchelf`。
- CI 使用 Qt 6.10.3（见 `.github/workflows/build.yml`）。

## 构建

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

常用目标：

- `rts-tools`、`rts-plot`、`rts-mem-analyzer`、`Flasher_cli`：可执行文件；
- `rts-common`、`rts-watcher`、`rts-analyzer-cli`、`rts-flasher-cli`：静态库（`rts-watcher` 包含 Watcher 的非界面逻辑；`rts-analyzer-cli` 与 `rts-flasher-cli` 分别为 ARM Memory Analyzer 与 Flasher 的纯标准 C++ 核心，不依赖 Qt）；
- `update_translations`：用 lupdate 把界面文字提取到 `.ts`；
- `package`：在 Linux 上生成 deb 包（需 Release 配置）；
- `test`：调用 ctest 运行测试。

CMake 默认开启 `RTS_BUILD_TESTS=ON`。警告级别为 MSVC `/W4`、其它平台 `-Wall -Wextra`，
新代码不应引入新警告。

## 测试

```sh
ctest --test-dir build --output-on-failure
```

按名称筛选相关测试：

```sh
ctest --test-dir build -R test_protocolparser --output-on-failure
```

现有测试与覆盖范围：

| 测试 | 覆盖内容 |
| --- | --- |
| `test_plotprotocol` | 管道帧编解码、增量拆帧、异常输入 |
| `test_plotroundtrip` | `PlotServer` 与 `PlotClient` 经真实本地管道的同进程集成，多面板共用分组合并 |
| `test_plotcanvas` | 绘图画布（暂停冻结回归，需 QApplication） |
| `test_csvparser` | CSV 行切分 |
| `test_protocolparser` | 二进制协议切帧、校验、位分组与组包 |
| `test_unpackconfig` | 解包配置 JSON 与协议字段派生 |
| `test_unpackrowlist` | 行列表增删、值保留与命中测试（需 QApplication） |
| `test_updatechecker` | 版本比较与 Release 解析（不发网络请求） |
| `test_jlinkdevicelist` | J-Link 设备列表解析 |
| `test_flmfile` | FLM 解析与固件镜像解析（纯标准 C++ 核心） |
| `test_watcher` | ELF 数据符号提取、DWARF 类型/数组/结构体解析、变量值格式与数值转换 |
| `test_flashalgo` | Flasher 烧录算法执行（假探针，纯标准 C++ 核心） |
| `test_gdbremoteprobe` | Flasher GDB 远程协议（本机假服务端） |
| `test_mem_analyzer_cli` | ARM Memory Analyzer 纯 C++ 核心（界面与命令行共用）：ELF 节/符号提取与过滤、GNU ld 与 Keil armlink MAP 的内存区域/输入节/符号解析、`.data` 加载镜像计入 FLASH、区域推断、map 符号回退、无 MAP 时的 DWARF 源文件归属与 JSON 输出 |

需要窗口的测试在 `tests/CMakeLists.txt` 中设置了 `QT_QPA_PLATFORM=offscreen`；在无显示环境
直接运行 ctest 时也可以整体设置该环境变量。测试源文件在 `tests/CMakeLists.txt` 中逐个列出，
新增源文件或新测试需要同步注册。

## 翻译

界面源文字使用英文并包裹 `tr()`，中文翻译位于 `resources/rts-tools_zh_CN.ts` 与
`resources/rts-plot_zh_CN.ts`，构建时由 `qt_add_translations()` 编译进二进制，按
`common/translation.h` 保存的语言选择加载（`system` / `zh_CN` / `en`）。新增或修改文字后：

```sh
cmake --build build --target update_translations
# 用 Qt Linguist 或直接编辑 .ts 补充译文，然后重新构建
```

界面切换语言时通过 `changeEvent()` / `retranslateUi()` 重新设置文本。

## 打包与 CI

- Linux：`cmake --build build --target package` 生成 deb，安装到 `/opt/rts-tools`，
  部署 Qt 运行时与插件并在 `/usr/bin` 创建符号链接。
- Windows：`cmake --install build --config Release --prefix <abs-path>` 部署 Qt DLL 与插件，
  CI 打成 zip。
- `.github/workflows/build.yml`：Linux deb、Windows portable 两个构建任务，tag `v*` 时由
  release 任务附加产物到 GitHub Release。
- 图标由 `tools/make_icons.py` 生成，资源路径保持 `:/theme/images/<name>`，与 `.ui` 样式表
  中的引用一致。

## 运行数据目录

`appDataDir()` 默认返回可执行文件目录，便于随程序拷贝；目录不可写或处于 AppImage 时回退到
`QStandardPaths::GenericDataLocation/rts-tools`。`logs/`、`settings/`、`run/` 均位于其下。
排查配置或端点问题时优先检查这两个位置。

## 改动后检查清单

1. 新源文件加入 `CMakeLists.txt` 对应 target，测试源文件加入 `tests/CMakeLists.txt`。
2. 运行覆盖改动的最小测试集；涉及公共协议或共享模块时运行完整 ctest。
3. 界面文字变更已包裹 `tr()` 并更新对应 `.ts`。
4. 协议或配置结构变化时同步更新调用方、持久化读写与测试，必要时更新 `.github/` 下的 AI 文档。
5. 不提交 `build/`、`.qm` 等生成文件。
