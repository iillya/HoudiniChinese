# HoudiniChinese

正式版 **v1.0.0**。当前完成编译、回归与实机加载验证的目标是 Windows x64
Houdini 22.0.368 / Qt 6.8.3；Qt 5 引擎尚未发布。

HoudiniChinese 是面向 Windows 版 Houdini Qt 6 x64 构建的
纯显示层中文插件。它通过 Houdini 官方 Package 机制加载，不需要安装器，
也不需要单独的中文启动器。仓库中的默认 Package 配置面向 Houdini 22.0，DLL 由源码构建生成；
加载器先识别宿主环境，再校验包内引擎的 HDK API 和完整 Qt 版本。
目前发布和实测的引擎仍是 Houdini 22.0.368 / Qt 6.8.3；不将其他版本标为已支持。

## 使用方式

1. 关闭 Houdini。
2. 将 `HoudiniChinese.json` 和 `HoudiniChinese` 文件夹复制到：
   `%USERPROFILE%\Documents\houdiniX.Y\packages\`
3. 正常启动 Houdini。左键单击顶部 Take 选择器后面的“中/英”可切换显示语言，
   右键单击可设置快捷键；左键单击作者名称可打开作者主页。

这两个按钮由一个紧凑的 Qt 容器统一排版，Qt 处理点击、悬停和拖出取消。
插件只读取原生 Desktop/Take 控件的边界，将按钮放在其后的空白区域，
不创建空子菜单，也不修改原生菜单的启用状态或鼠标事件。
窗口缩放时会重新定位；空白不足或无法识别布局时隐藏按钮，快捷键仍可使用。
该位置依赖 Houdini 内部布局，并非公开的菜单栏插入 API；其他版本需重新验证。

正确的目录结构如下：

```text
Documents\houdiniX.Y\packages\
|-- HoudiniChinese.json
`-- HoudiniChinese\
    |-- HoudiniChineseHook.dll    （不依赖 Qt/HDK 的加载器）
    |-- bin\HoudiniChineseEngine.dll
    |-- engine.json              （该包的构建信息）
    |-- HoudiniChinese.ini        （首次运行自动生成）
    |-- dictionary_manifest.json
    |-- licenses\               （插件及 Detours 许可证）
    |-- python3.13libs\          （按宿主 Python 目录生成）
    |   |-- pythonrc.py
    |   |-- uiready.py
    |   `-- houdini_chinese_startup.py
    `-- translations\
        |-- dictionary_help_zh.json
        |-- dictionary_menus_tools_zh.json
        |-- dictionary_nodes_parameters_zh.json
        |-- dictionary_pending_review_zh.json
        `-- dictionary_supplement_zh.json
```

## 更新与卸载

更新前先关闭 Houdini，然后用新版本完整覆盖上述 JSON 文件和
`HoudiniChinese` 文件夹。不要混用不同版本的 DLL、菜单文件和词典。

卸载时关闭 Houdini，删除以下两个目标即可，不会创建额外启动器或安装记录：

- `%USERPROFILE%\Documents\houdiniX.Y\packages\HoudiniChinese.json`
- `%USERPROFILE%\Documents\houdiniX.Y\packages\HoudiniChinese\`

## 设计边界

- 只替换绘制和测量阶段使用的显示文本。
- 不把译文写入工程、模型、节点名称、参数值、路径或用户输入；界面专用的布局与显示缓存可临时使用译文。
- 中英文切换只刷新显示缓存，不写回工程数据。
- 通用 Qt 文字绘制遇到离屏图像时，只有已识别的界面绘制范围会汉化；普通图像和可记录的导出绘制保持原文。无法判明归属的离屏界面文字可能仍显示英文。
- `QFontMetrics` 的数值测量覆盖 `Qt6Widgets` 和 Houdini 原生样式所在的 `libUI`；`libRE` 的共享测宽只在已确认的界面标签作用域内翻译。`elidedText` 在 QtWidgets 内部临时标签及已核实的原生标签绘制调用中先翻译全文、再按空间省略；原生调用通过导出符号与展开信息验证直接调用者，未知调用和输入保持原文。普通宿主和导出测量不放开，Qt Quick 的局部测宽与截断仍保留。
- Houdini 原生文字在绘制与测宽阶段翻译；文字虚函数优先挂接实现入口，
  若近地址空间不足导致挂接失败，则恢复虚函数表和导入表入口，保证材质树等
  已有显示路径仍可翻译。备用路径覆盖虚函数与跨 DLL 调用，不覆盖全部内部直接调用。
- 加载前检查实际 HDK API、Qt 各组件完整版本和引擎内嵌标识；引擎启动时再
  校验编译与运行环境。匹配失败时不执行该引擎的代码，可通过加载器状态接口查询具体原因。
- 当前实测环境为 Houdini 22.0.368、Windows x64、Qt 6.8.3。

## 版本兼容性

构建脚本按安装内容发现 Windows x64 Qt 6 HDK，不维护人工版本白名单。
当前运行实测仅为 Houdini 22.0.368 / Qt 6.8.3。同一发布系列、同 HDK API 和
完整 Qt 版本可以选中同一引擎，不强制为每个日常构建重编译，但仍需场景反馈。
加载器能识别 Qt 5/6，当前没有发布 Qt 5 引擎；识别能力不等于旧版本运行支持。

每个生成包的 `enable` 表达式只允许目标 `major.minor` 版本加载。即使同一
版本系列的日常构建使用不同 HDK API 标识，加载器也不会执行不匹配的引擎。
HDK API 标识可能跨多个日常构建保持相同，不能等同于完整 Houdini 构建号；
同 API、同 Qt 也不保证私有接口兼容。采用代表环境测试和实际用户诊断反馈，
没有测试过的组合不宣称完整覆盖；alpha/beta 尤其不能仅由 API 标识推断兼容。
Qt 私有布局接口还要求运行时版本与编译 SDK 完全一致。私有符号按能力逐项
解析；某项符号不存在时保留原有其他入口及备用路径。诊断报告按功能列出绘制、
测宽、布局和上下文的缺失入口。

## 从源码构建

安装 Visual Studio 2022 C++ Build Tools，并准备与目标 Houdini 完全匹配的
Qt 6 x64 MSVC SDK，然后运行 `tools\build.bat`。脚本会自动读取 Houdini
版本和 Qt DLL 版本；也可用 `HFS` 与 `QT6_BASELINE` 显式选择目标。可发布
安装压缩包位于 `dist\HoudiniChinese-v插件版本-Houdini-完整版本号.zip`，例如
`dist\HoudiniChinese-v1.0.0-Houdini-22.0.368.zip`。解压后将其中的 JSON 和
`HoudiniChinese` 文件夹复制到 Houdini 的 `packages` 目录。
`build\out\package\` 保留未压缩的测试暂存包，同级 DLL 只是构建产物。

构建输出目录带有专用归属标记。无论默认、矩阵还是自定义输出，已有非空目录
都必须带有正确归属标记；新目录或空目录可以直接使用。清理仅针对已校验输出
下的生成文件，并拒绝链接和目录联接。仓库内的输出只能放在 `build` 的子目录，
不能将项目根目录、源码目录或磁盘根目录作为输出。

本机装有多个 Houdini 版本时，用 `HFS` 显式指定目标安装目录，并用
`QT6_BASELINE` 选择完整版本匹配的 SDK；`HOUDINI_CHINESE_OUT` 可设置独立输出目录。
每个发布包只包含一个 `bin\HoudiniChineseEngine.dll`，内嵌资源记录 HDK、Qt 和
Houdini 构建身份。两份 DLL 的 Windows 版本属性及 `engine.json` 统一记录插件版本，
版本源为 `source/version.h`；ABI 协议版本保持独立。加载器先检查资源身份再执行引擎，
不通过文件名猜测兼容性。安装包只含运行文件、词典及许可证，不含测试、日志或用户配置。

开发目录按职责划分：

```text
source\
    loader.cpp           独立环境识别、引擎选择与加载诊断
    hook.cpp             插件入口、显示适配与模块协调
    translation\         查词、缓存、模板、编码与临时显示布局
    hooks\               Hook 清单、安装、诊断、模块扫描及兼容性
    ui\                  按钮、快捷键、设置与编辑焦点保护
    capture\             显式未翻译词条采集
    detours\             第三方挂接核心及许可证
tools\                   构建、打包与诊断工具；build.bat 为编译入口
source\package\          Houdini Package 配置与 Python 启动入口
tests\                   实际绘制/测宽、输入保护、包布局和发布清单回归
source\translations\     五份正式词典（按发布清单打包）
build\                   编译、测试及本地工具运行环境（Git 忽略）
dist\                    按 Houdini 完整版本区分的安装压缩包（Git 忽略）
```

运行 `tests\run_paint_boundary.bat` 验证控件、界面缓存、场景导出与字体测量边界。
运行 `tests\run_core.bat` 编译并验证词典解析、UTF-8、模板、模糊匹配、缓存、
布局、配置、挂载状态、重试和兼容性等 14 个独立模块回归。
运行 `tests\run_metrics_regression.bat` 验证实际 Hook 适配器、菜单/标签中英宽度恢复、字体变化和输入保护。
构建后运行 `tests\run_package.bat`，检查打包清单、真实加载路径和引擎内嵌 ABI 资源；
其中原生资源测试针对本机 Houdini 22.0.368 / Qt 6.8.3。测试不启动正式 Houdini。

本地开发时可用 `tools\launch_houdini.ps1 -Hfs "Houdini 安装目录"` 启动 GUI；
它仅清理子进程中的空 Houdini 环境变量和 Qt 测试环境，保留非空自定义搜索路径。
不要用空 `HOUDINI_PATH` 清理环境：这会取消默认资源搜索路径，导致字体和图标加载失败。
`tests\test_launch_environment.ps1` 验证此启动边界，不打开软件。

## 模块职责

- `hook.cpp`：加载宿主能力、注册文字 Hook、协调语言切换与刷新。
- `loader.cpp`、`hooks/engine_compatibility.h`：不依赖 Qt/HDK 的加载器和共享标识协议。
- `translation/display_text.h`：UTF-8、显示文本处理、富文本翻译与查词缓存。
- `translation/translation_json.h`、`placeholder_templates.h`：词典解析与模板匹配。
- `display_text_layout.h`：Qt 与 Qt Quick 共用的临时显示布局，保留全文统一格式，
  保护选择/编辑偏移；固定空间容纳不了完整译文时使用原布局，避免丢失尾字。
- `hooks/hook_registry.h`、`hook_diagnostics.h`：入口清单、运行状态及诊断报告。
- `hooks/hook_lifecycle.h`：启动策略、模块扫描、失败重试和运行环境校验。
- `hooks/import_hook.h`、`native_dispatch_hook.h`、`native_rtti.h`：
  导入表、虚表挂接与原生类型检查。
- `detours/`：保留当前进程内挂接需要的核心、指令搬移、模块查询源码和许可证；
  不包含本插件未使用的进程创建、离线映像修改及其他架构离线反汇编入口。
- `ui/input_events.h`：编辑焦点保护及快捷键按下、重复、释放事件。
- `ui/menu_buttons.h`：Qt 按钮交互与原生菜单行位置读取。
- `plugin_config.h`、`hotkey_settings.h`：统一 INI 配置和快捷键设置窗口。
- `capture/untranslated_capture.h`、`native_capture.h`：
  一次性词条采集、保存及原生控件与树的遍历。
- `tools/build.bat`、`prepare_build_output.ps1`：目标构建和生成目录的安全清理。
- `tools/create_dist.py`：发布白名单、完整性检查和原子替换 ZIP。

## 配置与开发采集

插件首次运行会在 DLL 旁生成唯一的配置文件 `HoudiniChinese.ini`：

```ini
[Plugin]
version=1

[Hotkey]
shortcut=F3
```

`shortcut` 由插件的快捷键设置窗口维护，保存为可读的单段组合键，例如
`F3` 或 `Ctrl+Shift+L`。组合键只接受 `Ctrl`、`Shift` 和 `Alt`，不接受
`Win`，并保留 `Shift + ~` 给一次性未翻译词条嗅探。按下该组合键时，插件
只临时开启一次采集：扫描窗口、隐藏/折叠页、菜单、组合框、完整树表模型及
无障碍文本，强制完成一轮自绘刷新，随后立即关闭采集并把增量合并保存到
`translations\untranslated_captured.pending.json`。采集所需的文件读取、
哈希表和 32 MiB 文本缓冲区只在按下该组合键后创建，保存成功后立即释放；
嗅探功能在正常后台运行时不轮询、不写盘。插件不再读取旧的
`Capture/enabled`、`hotkeys.json`、`capture.enabled` 或采集环境变量。
构建只打包 `tools/create_dist.py` 中列明的五份词典，运行时采集和个人配置不会进入发布包。
词典缺失或损坏时跳过该文件；其余有效词典继续工作，全无有效词典时保持英文。

## 占位符模板词条

动态数字和弹窗中的文件名可以使用人工审核的模板词条。模板统一写入
安装目录 `translations` 下自定义 `*_zh.json` 的 `templates` 对象：

```json
{
  "templates": {
    "Frame {current:int} of {total:int}": "第 {current:int} 帧，共 {total:int} 帧",
    "Progress: {value:percent}": "进度：{value:percent}",
    "Save changes to \"{file:path}\" before exiting?": "退出前是否保存“{file:path}”的更改？"
  }
}
```

数字类型允许 `int`、`number` 和 `percent`；支持符号、小数、规范的
千位分隔、科学计数法以及百分号前的空格。`path` 只用于明确弹窗句式中的文件名或路径，
最多 1024 个 UTF-16 单元，拒绝双引号、换行和控制字符，保留中文、空格、`&` 与分隔符。
原文和译文的占位符名称、类型必须
完全一致且各出现一次，但译文可以调整顺序。模板必须以固定文字开头，相邻
占位符会被拒绝；字面花括号写成 `{{` 和 `}}`。不支持任意 `text` 占位符；不对捕获值查词，
不改写节点、参数或工程数据。运行时先做普通精确匹配，未命中才尝试完整原文模板，
随后进入既有规范化查词；带中文文件名的句子只接受完整模板匹配。模板验证或匹配
失败时保持英文原文。


## Hook 清单、运行状态与覆盖验证

当前管理层用 `source/hooks/hook_registry.h` 统一登记全部 81 个绘制、测量、布局、上下文及采集入口，
保留原有重载和备用路径。导入表扫描分别记录新挂接、已挂接、零匹配和错误；
安装异常按安装组隔离，失败不会直接中断后续安装组。启动后每两秒检查，满一分钟
改为每十五秒检查，整个会话持续处理新增模块、新注册入口和失败待办。
导入表失败按 5、10、20、40、60 秒退避；实际执行在下一次扫描时发生。
内联安装仍保留三次尝试预算，避免反复暂停宿主线程，失败原因由状态报告保留。
正式 Package 默认开启已验证的 Qt 内联路径和 UI_Look 启动完成后的挂载恢复，
分别使用 `HOUDINI_CHINESE_QT_INLINE` 与 `HOUDINI_CHINESE_LATE_LOOK_RECOVERY`。
恢复最多追加一次安装尝试；正常运行不保存诊断文件。

诊断计数默认关闭，仅显式启用后统计入口命中、译文、查词未命中和编辑保护。
绘制期间不写日志、不保存界面原文；JSON 报告只在显式请求时由 GUI 线程原子写出。
加载器导出 `HoudiniChineseGetLoaderStatus`、`HoudiniChineseEnableHookDiagnostics` 和
`HoudiniChineseRequestHookReport` 供接口诊断。包内启动脚本支持显式诊断输出目录；
正常启动不保存界面截图或持续记录原文。自动边界和包测试通过不等于全部 Houdini 界面已通过验收。
