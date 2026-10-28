# CMakeForge — ARM 嵌入式工程配置生成器

CMakeForge 是 XToolbox 解决方案中的独立工具项目，用于扫描已有的 ARM 嵌入式工程，并生成可复用的 CMake 与 VS Code 配置，减少手工整理源文件、头文件目录、处理器参数和调试器路径的工作。

项目采用本仓库的 C++17、MSVC v145、Windows SDK 10.0、Win32 和 DirectX 11 环境，引用现有 ImGui 静态库，复用 XToolbox 中文字体。入口、界面、设置、Windows 对话框和配置生成分别维护。

> 当前处于早期开发阶段。生成配置前建议先提交目标工程，便于检查和回退生成结果。

## 主要功能

- 通过输入绝对路径或 Windows 文件夹选择器限定工程扫描范围。
- 扫描 C、C++、汇编源文件、头文件目录和链接脚本。
- 配置 Cortex-M/R/A 处理器、Float ABI、FPU 类型、自定义 CPU 参数和预定义宏。
- 生成根 `CMakeLists.txt`、`CMakePresets.json`、ARM GNU 工具链文件和嵌入式目标文件。
- 提供与优化等级菜单一致的 8 种构建预设：-O0、-O1、-O2、-O3、-Os、-Ofast、-Og、-Oz。
- 可选生成 VS Code 配置，并选择 Microsoft C/C++（cpptools）或 clangd。
- clangd 模式可自动查找 ARM GNU GCC、配置 `query-driver`，并控制内联提示和自动补全头文件（默认关闭，勾选后在代码补全时自动添加 `#include`）。
- 支持 OpenOCD、ST-LINK GDB Server、SEGGER J-Link 和 pyOCD 调试启动器。
- 自动发现非默认磁盘中的 STM32CubeIDE、ST-LINK GDB Server 和 STM32CubeProgrammer，也允许手动覆盖路径。
- 用户配置保存在 `%LOCALAPPDATA%/XToolbox/CMakeForge/settings.ini`，不会写入 XToolbox 源码目录。
- 只更新带有 CMakeForge 标记或内容为空的目标文件，保护已有的非空用户配置。

## 界面与生成流程

1. 启动 XToolbox，点击 **CMakeForge**；也可以直接运行同目录的 `CMakeForge.exe`。
2. 输入或选择嵌入式项目根目录。
3. 设置项目名称、处理器、浮点选项、额外编译参数和预定义宏。
4. 如需 VS Code 支持，选择 IntelliSense 提供程序和调试启动器。
5. 检查自动发现的 ARM GCC、ST-LINK 配置，并按需指定 J-Link GDB Server。
6. 点击“扫描并生成 CMake 环境”。
7. 在目标工程中选择 CMake 预设并执行配置、构建或调试。

目标工程至少需要包含一个可编译的 C/C++/汇编源文件和一个 `.ld` 链接脚本。扫描发现多个链接脚本时，目前会按稳定顺序选择第一个并显示警告。

## 生成内容

```text
<project-root>/
├─ CMakeLists.txt
├─ CMakePresets.json
├─ .clangd                    # 选择 clangd 时生成
├─ cmake/
│  ├─ gcc-arm-none-eabi.cmake
│  └─ embedded/
│     └─ CMakeLists.txt
└─ .vscode/                    # 可选
   ├─ launch.json
   └─ settings.json
```

生成器会跳过 `.git`、`.vs`、`.vscode`、`.idea`、`build`、`cmake`、Debug/Release 输出目录以及常见 example/template 目录，避免把生成物或模板重复加入目标。

### 编译工具链选择

“编译工具链”下拉菜单提供 Arm GNU Toolchain、xPack ARM GCC 和自定义路径。
每个选项分别记住安装路径，可输入安装根目录、bin 目录或 arm-none-eabi-gcc.exe，
也可通过目录/文件选择器指定。“自动查找工具链”按所选类型查找常见安装位置；
未找到时手动选择。“检查工具和版本”显示所选 GCC 的版本输出。

所选安装统一提供 gcc、g++、汇编驱动、ld、ar、ranlib、objcopy、objdump、nm 和 size；
生成 VS Code 配置时还要求同目录下的 gdb。缺少工具会阻止生成，不会回退到 PATH
中的其他安装。clangd 的 query-driver、Cortex-Debug 的 gdbPath、armToolchainPath
和 objdumpPath 都随之更新，J-Link/OpenOCD 等调试服务器自身的路径仍独立配置。

选择工具链后，构建目录为 build/<工具链标识>/<ninja或make>/<预设名>。
标识由工具链类别、规范化安装路径和工具文件大小/修改时间计算，切换安装、
切换类别或工具文件更新后重新生成会使用独立目录；未变化的安装可复用已有目录。
不自动删除旧构建目录，不额外创建 .cmakeforge 设置文件夹。

切换工具链后重新生成、重新配置并构建，再重新启动调试。若 clangd 仍使用原来的
启动参数，执行 clangd: Restart language server 或重载 VS Code 窗口。
旧版设置会保留原 GCC 路径；工具界面默认 Arm GNU Toolchain，未选择路径时尝试自动查找。

### 构建工具选择

CMakeForge 的“构建工具”下拉菜单支持 Ninja（默认）和 Make（mingw32-make），
选择自动保存在现有工具设置中，旧版设置默认使用 Ninja。两种方式都使用 ARM GCC 编译和链接。

- Ninja：生成器为 Ninja，输出目录按工具链标识隔离。
- Make：Windows 下生成器为 MinGW Makefiles，使用该工具链独立的 make 构建目录；
  需要 mingw32-make.exe 位于 PATH，使用 Windows 命令行或 PowerShell 构建。

更换构建工具后点击“扫描并生成 CMake 环境”，然后重新配置和构建。
两种工具使用独立目录，避免复用不兼容的 CMakeCache.txt；8 个优化预设名称和调试信息选择不变。
构建命令统一使用 cmake --preset <预设名> 和 cmake --build --preset <预设名>。

### 构建预设

| 显示选项 | 预设名称 | CMake 类型 | 默认编译标志（调试信息开启） |
| --- | --- | --- | --- |
| None (-O0) | Debug | Debug | -O0 -g3 |
| Optimize (-O1) | O1 | O1 | -O1 -g3 |
| Optimize more (-O2) | Embedded-O2 | RelWithDebInfo | -O2 -g3 |
| Optimize most (-O3) | O3 | O3 | -O3 -g3 |
| Optimize size (-Os) | Release | Release | -Os -g3 |
| Optimize fast (-Ofast) | Ofast | Ofast | -Ofast -g3 |
| Optimize for debug (-Og) | Og | Og | -Og -g3 |
| Optimize aggressively for size (-Oz) | Oz | Oz | -Oz -g3 |

配置与构建预设均按上述顺序生成。原有 Debug、Embedded-O2、Release 名称及优化等级保持兼容。优化等级与调试信息独立，默认所有等级的 C/C++ 都保留 -g3，汇编也使用 -g3；关闭调试信息时统一使用 -g0。

界面中的“生成调试信息”默认开启，生成成功后保存在目标工程的
工具链文件 cmake/gcc-arm-none-eabi.cmake 的单行 set(CMAKEFORGE_DEBUG_INFO ON)
中；关闭时该值为 OFF。可以通过界面或直接修改这一行选择 ON/OFF。
重新生成前读取该值，切换工程时加载各自的选择，不再创建 .cmakeforge 文件夹。
此保留规则仅针对该调试开关；生成文件中的其他手动改动仍可能被覆盖。
旧版 .cmakeforge/debug-info.txt 仅作为迁移后备（工具链中的选择优先），迁移成功后
删除识别为生成器所有的旧设置文件，并仅在目录为空时删除目录，保留其他文件。
没有已保存选择的工程默认开启；非法或重复赋值会报错，避免静默重置用户选择。

可以在 CMakeUserPresets.json 的用户预设中继承任一优化预设，并设置
CMAKEFORGE_DEBUG_INFO 为 ON 或 OFF，或者在配置时使用
cmake --preset O1 -DCMAKEFORGE_DEBUG_INFO=ON。生成器不会写入 CMakeUserPresets.json。
优先级为 CMake 显式变量（含用户预设和已有缓存）高于工程默认值；若之前用 -D 设置过，
可用 cmake --preset O1 -U CMAKEFORGE_DEBUG_INFO 恢复工程默认值。
未显式覆盖时，重新生成后的默认值会在下次配置时生效，不依赖删除缓存。

升级后重新生成配置，再重新配置并干净重建所选预设，确保 Cortex-Debug 使用新 ELF。
调试信息开启不保证优化后的每条指令都对应源码；验证时应检查 ELF 的 .debug_line
以及 arm-none-eabi-addr2line 的源码行号，而不能只检查编译成功。

在生成后的目标工程根目录运行：

```powershell
cmake --preset Debug
cmake --build --preset Debug

cmake --preset Embedded-O2
cmake --build --preset Embedded-O2
```

`Embedded-O2` 的调试信息保留在 ELF 中；由 `objcopy` 生成的 `.bin`/`.hex` 不包含这些调试段。

## VS Code 集成

生成 VS Code 配置需要按用途安装：

- CMake Tools：读取 `CMakePresets.json`、配置并构建目标。
- Cortex-Debug：连接嵌入式 GDB Server。
- Microsoft C/C++ 或 clangd：二选一作为主要代码分析器。

cpptools 模式通过 `ms-vscode.cmake-tools` 获取编译参数。clangd 模式使用当前 CMake Tools 构建目录中的 `compile_commands.json`，并为选定的 `arm-none-eabi-gcc/g++` 写入长路径和 Windows 8.3 短路径 `query-driver` 白名单。

选择 clangd 时，CMakeForge 在目标项目根目录生成独立的 `.clangd`，通过 `CompileFlags.Add: [--target=arm-none-eabi]` 显式指定 ARM 裸机目标平台（gcc-arm-none-eabi 工具链），具体内核和浮点参数继续从编译数据库读取；使用 `Completion.ArgumentLists` 控制函数参数占位符（默认 `Delimiters`，仅插入括号；勾选“函数补全填入参数占位符”后为 `FullPlaceholders`），使用 `Completion.HeaderInsertion` 控制自动添加头文件（默认 `Never`，勾选后为 `IWYU`），使用 `InlayHints.Enabled` 控制内联提示，并通过 `Diagnostics.UnusedIncludes: None` 关闭未使用头文件诊断。VS Code 设置保留编辑器显示开关、动态构建目录和 `query-driver` 启动参数。重复生成会更新带有 CMakeForge 标记的 `.clangd`；已有的用户自建非空文件受到保护。关闭 VS Code 配置生成或选择 cpptools 时，不生成或修改 `.clangd`。

CMakeForge 只生成工作区设置，不安装、启用或禁用 VS Code 扩展。切换分析器后应自行调整扩展状态，并执行 `Developer: Reload Window`。

调试器还需要对应的软件：

- OpenOCD：目标/探针配置文件需要按开发板补充。
- ST-LINK：需要 ST-LINK GDB Server 和 STM32CubeProgrammer。
- J-Link：需要 SEGGER 软件和准确的 Device Identifier。GDB Server 路径可以留空，让 Cortex-Debug 使用系统 PATH 或自身设置；也可以选择具体的 `JLinkGDBServerCL.exe`，将该路径写入 `launch.json`。
- pyOCD：需要 pyOCD 及相应目标支持包。

## 构建与运行

在 Visual Studio 打开仓库根目录的 `XToolbox.slnx`，选择 `Debug | x64` 或 `Release | x64`，生成解决方案。也可以单独生成 `CMakeForge` 项目并将其设为启动项目。独立 CMakeForge 项目还支持 x86（项目内部为 Win32），Debug / Release 的 x64 和 Win32 均已构建验证；解决方案主验证平台仍为 x64。

```text
Build/bin/x64/Debug/CMakeForge.exe
Build/bin/x64/Release/CMakeForge.exe
```

XToolbox 启动器从自身可执行文件目录启动 CMakeForge，直接运行 CMakeForge 时关闭主窗口即可退出。运行时需保留旁边的 `assets/fonts/SourceHanSansCN-Regular.otf` 和 `OFL.txt`，构建会自动复制。无需复制旧仓库的 ImGui、工程配置或构建产物。

编译桌面工具只需 Visual Studio 的“使用 C++ 的桌面开发”工作负载、MSVC v145、Windows SDK 及已初始化的本仓库子模块。ARM GCC、CMake、Ninja/Make、VS Code 和调试服务器只在生成或验证嵌入式工程时需要。

## 迁移兼容与目录

原工具的 CMake、预设、VS Code、clangd、调试器和工具链功能均保留；窗口和工程组织遵循本仓库独立工具的方式。

```text
CMakeForge/
├─ CMakeForge.vcxproj       # 引用现有 ImGui 静态库
├─ main.cpp                # Win32 / DX11 生命周期
├─ application/            # 用户设置读写
├─ generation/             # 扫描、工具链解析与环境生成
├─ platform/               # Windows 文件、目录选择器
└─ ui/                     # CMakeForge 界面与选项
```

- 继续读取 `%LOCALAPPDATA%/XToolbox/CMakeForge/settings.ini`，兼容 v1～v14；使用同一 Windows 用户启动时，原工程路径、处理器、浮点、宏、分析器、调试器和三类工具链路径会自动恢复。
- 保存仍使用 v14 格式，通过临时文件及原子替换避免写入失败时破坏已有设置。读取失败返回失败，不将无法读取的文件视为首次启动。
- 路径在 UTF-8 与 Windows Unicode API 之间显式转换，支持中文工程目录、源码、链接脚本与工具路径。
- `CMakeUserPresets.json`、不带生成标记的已有非空配置以及未识别的旧设置文件受到保护。
- 旧工程中的调试信息开关和已有构建目录沿用原兼容规则，不会因桌面工具迁移而自动删除。

## 本地回归验证

测试源码和脚本仅保存在本地 `Temp/tests/CMakeForge/`，不纳入 Git，也不随仓库克隆提供。正式程序构建与运行不依赖它们。仅当本地仍保留这些文件时，可在仓库根目录运行：

```powershell
# 自动定位 Visual Studio 并初始化 MSVC；自动补充 VS 自带 Ninja / CMake 路径。
.\Temp\tests\CMakeForge\run.ps1

# 无需 ARM GCC 的核心验证。
.\Temp\tests\CMakeForge\run.ps1 -CoreOnly

# 保留核心验证和三类工具链 × 两种构建后端的真实编译，跳过完整优化等级矩阵。
.\Temp\tests\CMakeForge\run.ps1 -ToolchainOnly
```

完整测试需要 ARM GNU 工具链（含 GCC、G++、GDB、readelf、nm、addr2line 等）以及 `mingw32-make.exe` 在 PATH。测试仅在 `Temp/runs/CMakeForge/` 下生成隔离工程和设置，不会改写用户的实际配置。每次运行使用独立目录，失败现场保留以便排查。仅删除 `Temp/runs/CMakeForge/` 可清理产物；删除整个 `Temp` 会连同本地测试源码和脚本一起删除，无法通过 Git 恢复。

- 设置：所有字段、Unicode/引号/多行宏往返，v12/v13 迁移，非法选项保护，读取失败与保存替换失败时保留原配置。
- 扫描与生成：C/C++/汇编扩展、头文件目录、排除规则、多链接脚本、宏转义、八种预设、cpptools/clangd 配置、四种调试器、中文路径、用户文件保护。
- 工具链：安装根目录/bin/GCC 路径归一、缺少工具检查、类别与路径隔离、工具更新使缓存标识变化、GDB/binutils/clangd 路径同步。
- 真实 ARM 构建：Ninja/Make × 八个优化等级 × 调试信息开关，共 32 组；核对 C/C++/汇编编译参数、ELF `.debug_line` 与源文件行号。
- 配置兼容：工程默认值、手动修改、用户预设与命令行覆盖、已有缓存切换、旧 `.cmakeforge` 迁移清理、工程间隔离及非法/重复开关保护。

三种工具链类别测试使用本机已安装的同一 ARM GCC，验证选择和路径连接逻辑；真实 xPack 二进制兼容性需要独立安装后验证。调试配置生成测试不连接真实开发板，也不替代 OpenOCD/ST-LINK/J-Link/pyOCD 的实机调试。

## 当前边界

- 桌面程序面向 Windows / DirectX 11；生成器面向 ARM GNU bare-metal 工程，不生成 STM32CubeMX 源码。
- 自动扫描不能可靠推断全部芯片、链接脚本和板级调试参数；多个链接脚本稳定选择第一个并提示。
- OpenOCD 配置文件、pyOCD Target ID 及具体板卡参数需要按项目补充。
- 生成器不是通用 CMake 解析器，复杂多目标项目可能需要进一步维护生成结果。
- 生成器会逐个检查和写入文件，遇到受保护文件会中止；此前成功写入的其他生成文件可能已更新。

第三方字体与 ImGui 沿用主仓库现有资源及许可证，分别见 `../XToolbox/assets/fonts/OFL.txt` 与 `../ThirdParty/imgui/LICENSE.txt`。
