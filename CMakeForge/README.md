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
- 生成前预览全部文件，以历史基准合并开发者修改；存在未解决冲突时整批停止写入。

## 界面与生成流程

1. 启动 XToolbox，点击 **CMakeForge**；也可以直接运行同目录的 `CMakeForge.exe`。
2. 输入或选择嵌入式项目根目录。
3. 设置项目名称、处理器、浮点选项、额外编译参数和预定义宏。
4. 如需 VS Code 支持，选择 IntelliSense 提供程序和调试启动器。
5. 检查自动发现的 ARM GCC、ST-LINK 配置，并按需指定 J-Link GDB Server。
6. 点击“扫描并生成 CMake 环境”。
7. 在目标工程中选择 CMake 预设并执行配置、构建或调试。

切换到另一个有效目录时，项目名称自动更新为该目录名，仍可手动修改。重新选择同一目录或重启工具会保留已保存的手动名称；路径暂时无效时不改名。

切换已有工程时，从其工具链、扫描配置和 VS Code 配置读取 CPU/FPU、预定义宏、构建后端及调试芯片参数，不再直接沿用上一个工程的板级参数。无法识别现有配置时停止生成并提示检查，不静默使用旧工程的参数。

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

固件统一放在 `build/<预设名>/`，只包含 ELF、HEX、BIN 和 MAP。
CMake 缓存、对象文件、Ninja/Make 文件及编译数据库集中在 `build/.cache/<预设名>/`。
例如 `Embedded-O2` 的固件位于 `build/Embedded-O2/`，中间文件位于
`build/.cache/Embedded-O2/`，不再增加工具链哈希和构建后端层级。

工具链身份和 CPU/FPU 参数记录在标准 CMake 缓存中。编译器安装或处理器参数变化时，
配置阶段拒绝复用不兼容缓存并提示清理对应中间目录；不会自动删除固件或配置。
旧版没有兼容性记录的已有编译缓存也需要重新创建。调试信息开关仍可直接更新已有缓存。
直接使用 `cmake -S ... -B ...` 而不使用预设时，默认输出到该构建目录的 `firmware/`；
开发者显式设置的 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 或目标输出目录继续有效。

旧的深层构建目录不会被搬运或自动删除。新布局构建成功后，可另行确认清理旧目录。
修改过的预设路径按现有三方合并规则保留；普通旧模板可迁移到新布局。

切换工具链后重新生成、重新配置并构建，再重新启动调试。若 clangd 仍使用原来的
启动参数，执行 clangd: Restart language server 或重载 VS Code 窗口。
旧版设置会保留原 GCC 路径；工具界面默认 Arm GNU Toolchain，未选择路径时尝试自动查找。

### 构建工具选择

CMakeForge 的“构建工具”下拉菜单支持 Ninja（默认）和 Make（mingw32-make），
选择自动保存在现有工具设置中，旧版设置默认使用 Ninja。两种方式都使用 ARM GCC 编译和链接。

- Ninja：生成器为 Ninja。
- Make：Windows 下生成器为 MinGW Makefiles；
  需要 mingw32-make.exe 位于 PATH，使用 Windows 命令行或 PowerShell 构建。

更换构建工具后点击“扫描并生成 CMake 环境”，然后重新配置和构建。
两种工具使用相同的短目录规则，不能混用缓存；切换时 CMake 会拒绝不匹配的生成器，
需清理对应的 `build/.cache/<预设名>/` 后重新配置。其他预设及固件目录保持不动。
8 个优化预设名称和调试信息选择不变。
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
其他手动修改同样受生成基准和冲突检查保护；调试开关的引号及行尾注释也会保留。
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

选择 clangd 时，CMakeForge 在目标项目根目录生成独立的 `.clangd`，通过 `CompileFlags.Add: [--target=arm-none-eabi]` 显式指定 ARM 裸机目标平台（gcc-arm-none-eabi 工具链），具体内核和浮点参数继续从编译数据库读取；使用 `Completion.ArgumentLists` 控制函数参数占位符（默认 `Delimiters`，仅插入括号；勾选“函数补全填入参数占位符”后为 `FullPlaceholders`），使用 `Completion.HeaderInsertion` 控制自动添加头文件（默认 `Never`，勾选后为 `IWYU`），使用 `InlayHints.Enabled` 控制内联提示，并通过 `Diagnostics.UnusedIncludes: None` 关闭未使用头文件诊断。VS Code 设置保留编辑器显示开关、动态构建目录和 `query-driver` 启动参数。重复生成只更新 `.clangd` 的生成区块；手工修改与生成修改重叠时停止并展示冲突。没有历史基准的用户配置不会自动覆盖。关闭 VS Code 配置生成或选择 cpptools 时，不生成或修改 `.clangd`。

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
- `CMakeUserPresets.json` 和未识别的旧设置文件不由生成器修改；其他配置通过基准、用户区域及冲突预览保护。
- 旧工程中的调试信息开关和已有构建目录沿用原兼容规则，不会因桌面工具迁移而自动删除。

## 重新生成与开发者修改

点击“扫描并生成 CMake 环境”会先打开变更预览，此时没有写入工程文件。列表显示新增、更新、保留、合并并保留手写及冲突状态；左右两栏显示当前内容和合并结果（冲突时显示生成候选）。全部冲突解决后才允许应用。应用时会重新核对文件和生成基准，编辑器在预览后保存过的文件需要重新扫描。

预览与 XToolbox 使用相同的 ImGui 多视口机制，可以移动、调整大小并拖出主窗体，拖出后由独立的平台窗口显示，不会被主窗体边界裁切。

预览标题栏右上角提供最大化／还原和关闭按钮。最大化使用当前显示器的可用区域，还原恢复原位置与大小；关闭只取消预览，等同于“取消，不写入”。

文本对比提供左右行号与行对齐，删除标红、新增标绿，修改行内的差异加深显示；换行符差异标注为 LF、CRLF 或 EOF。默认折叠相同内容，差异前后保留 3 行上下文，点击折叠行可展开，也可勾选“显示完整文件”。“上一处差异 / 下一处差异”循环定位修改块，切换文件或处理方式后重新定位首处差异。默认同步纵向滚动，可取消同步分别查看；长行可横向滚动。

拖动文件列表下方分隔线可调整列表高度，“展开对比区域”隐藏列表以便集中检查。两侧支持鼠标拖选、Shift 扩展选择、Ctrl+A 和 Ctrl+C，以及复制选中内容或整侧全文；复制保留原文，不包含行号及用于对齐的空白行。右侧明确区分准备写入的内容、尚未解决冲突的生成候选和不写入状态。对比组件仅用于只读显示，不参与生成、合并和文件写入。大范围不相似的长文件使用有界的块对比并显示提示，仍提供完整原文。

默认规则：

- 根 `CMakeLists.txt` 的 `# CMAKEFORGE BEGIN/END generated:<名称>` 区块由生成器维护。区块外的库、源码、目录、条件逻辑、注释和顺序原样保留。不要删除或复制区块标记；标记损坏时停止生成。
- 直接在原 `CMakeLists.txt` 的用户区域添加库、源码、目录和自定义逻辑，不要求拆到新文件。新工程不再生成 `user-before-project.cmake` 或 `user-target.cmake`；旧工程已经存在的扩展文件继续兼容，不重写其中的内容。
- 工具链、扫描环境、`.clangd` 采用生成区块保护。区块内按行三方合并，用户修改与生成修改互不重叠时自动合并；重叠修改进入冲突预览。保留某行手写内容不影响同一区块内其他行继续更新。`.clangd` 需要新增独立 YAML 文档时可在区块外使用 `---`。
- `CMakePresets.json` 按预设名称和字段合并，`.vscode/settings.json` 按键合并，`launch.json` 按之前生成的调试配置名称匹配。自定义配置、字段、删除和 JSONC 注释会保留；重复名称/键、非法文档及身份歧义会阻止更新。普通数组双方都修改时不猜测合并。
- 切换 cpptools/clangd、调试器或构建后端，也使用相同保护规则。禁用的输出不会被清理或重写，重新启用时继续用之前的基准比较。

冲突可在预览中选择：

- **合并更新，冲突处保留手写修改**：只在重叠的行或 JSON 字段保留当前内容，同时应用其他可合并的更新，并保存新的生成基准。文件以后继续参与合并；若双方再次修改同一处，仍需审阅冲突。已删除的文件可选择保留删除状态。批量保留按钮只处理能安全识别的文件，不会跳过损坏的文档或区块标记。
- 重新生成不提供覆盖现有整文件的选项。已删除的文件可以明确选择重新生成；确实要从空白配置重建时，使用独立的删除功能并再次确认。
- 也可取消，在编辑器中处理差异，再重新扫描。

旧版本工程没有可靠基准时，只自动接纳能匹配旧模板的文件，以及旧根文件中明确的用户扩展区域。可识别结构中的其他改动会进入接纳预览；选择合并保留后将现有差异作为手写修改，后续生成继续合并。无法识别的脚本结构、损坏的标记或非法 JSON 必须先手工修复或迁移，不能推断任意脚本执行顺序。旧状态中的“整文件交由开发者维护”标记会自动移除，已有生成基准及手写内容继续用于三方合并。

扫描排除项保存在目标工程的 `.cmakeforge/exclude.txt`，由开发者维护。每行一个相对根目录的文件或目录路径；目录规则也排除全部子项，空行和以 `#` 开始的行忽略。不支持通配符、绝对路径和 `..`。例如：

```text
# 长期排除可选模块；重新扫描也不会加回来
01_App/experimental.c
optional/module/
```

生成基准保存在工具的本地缓存 `%LOCALAPPDATA%/XToolbox/CMakeForge/projects/<工程路径标识>/`，不再在目标工程新建 `.cmakeforge` 目录。生成的 CMake 配置不依赖该缓存，单独复制工程即可构建；换机器或移动目录后，首次生成会保守接纳现有文件，保留已有内容。旧工程的 `.cmakeforge/generation-state.json` 可用于首次迁移，已有文件不会被擅自清理。

写入前先完成全部合并检查并暂存候选。本地缓存中的 `pending-update.json` 是中断恢复记录；发现它时正常生成会停止，可使用“恢复到上次生成前”。恢复会核对原内容和候选内容，文件若被第三方继续修改则停止，保留现场供人工处理。`last-update.json` 保存最近一次成功更新的原内容及候选。旧版工程内的中断记录也能恢复。不要手工删除尚待恢复的记录。

本工具的本地测试源码、夹具、脚本、日志与产物仍全部放在根目录 `Temp/`，测试时本地缓存也重定向到 Temp，不提交 Git。

### 删除生成配置

“删除生成配置...”先列出当前目录中实际存在的目标文件，不立即删除。核对目录和清单，勾选确认后，再点击“确认删除上述全部配置”才执行；取消或关闭窗口不写文件。即使文件已经手工修改、失去生成标记或设置只读，也会在确认后删除。

范围固定为根 `CMakeLists.txt`、`CMakePresets.json`、`.clangd`、`cmake/gcc-arm-none-eabi.cmake`、`cmake/embedded/CMakeLists.txt`、两份 `cmake/user-*.cmake` 扩展、`.vscode/settings.json`、`.vscode/launch.json`，以及 `.cmakeforge` 中的生成基准、最近更新备份和旧调试开关记录。不会递归删除目录，也不会删除源码、链接脚本、`CMakeUserPresets.json`、扫描排除规则或其他自建配置。删除后可以重新生成。

执行前再次核对清单及文件内容；预览后发生修改会拒绝删除并要求重新检查。删除也会清除此工程的本地生成记录。部分删除失败时尝试恢复原内容和属性；中断记录为工具本地缓存中的 `pending-delete.json`，存在时阻止生成或再次删除，使用“恢复到上次生成前”恢复；若中断后文件又被外部修改则停止恢复，保留现场。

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
- 再生成保护：用户区域与扩展文件、BOM/换行、JSONC 注释、配置删除、旧模板及旧归属迁移、局部冲突保留后的持续更新、过期预览、写入失败回滚、中断恢复和显式排除。删除配置验证覆盖未确认、预览后修改、只读及非 UTF-8 文件、失败回滚、恢复和精确删除范围。
- 工具链：安装根目录/bin/GCC 路径归一、缺少工具检查、类别与路径隔离、工具更新使缓存标识变化、GDB/binutils/clangd 路径同步。
- 真实 ARM 构建：Ninja/Make × 八个优化等级 × 调试信息开关，共 32 组；核对 C/C++/汇编编译参数、ELF `.debug_line` 与源文件行号。
- 配置兼容：工程默认值、手动修改、用户预设与命令行覆盖、已有缓存切换、旧调试信息 sidecar 迁移清理及新生成基准、工程间隔离及非法/重复开关保护。

三种工具链类别测试使用本机已安装的同一 ARM GCC，验证选择和路径连接逻辑；真实 xPack 二进制兼容性需要独立安装后验证。调试配置生成测试不连接真实开发板，也不替代 OpenOCD/ST-LINK/J-Link/pyOCD 的实机调试。

## 当前边界

- 桌面程序面向 Windows / DirectX 11；生成器面向 ARM GNU bare-metal 工程，不生成 STM32CubeMX 源码。
- 自动扫描不能可靠推断全部芯片、链接脚本和板级调试参数；多个链接脚本稳定选择第一个并提示。
- OpenOCD 配置文件、pyOCD Target ID 及具体板卡参数需要按项目补充。
- 生成器不是通用 CMake 解析器，复杂多目标项目可能需要进一步维护生成结果。
- 不进行任意 CMake/YAML 语义推断。双方修改重叠的行或无法安全对齐的文本时保守报冲突；JSON 的普通数组按整体比较，预设与调试配置按名称匹配，重命名有歧义时停止。
- 多文件写入不具备文件系统级原子性。通过持久事务记录及逐文件替换实现失败回滚；断电/进程中断后需恢复。恢复发现额外修改时保留现场，避免覆盖新的工作。

第三方字体与 ImGui 沿用主仓库现有资源及许可证，分别见 `../XToolbox/assets/fonts/OFL.txt` 与 `../ThirdParty/imgui/LICENSE.txt`。
