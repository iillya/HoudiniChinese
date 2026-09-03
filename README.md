# HoudiniChinese

HoudiniChinese 是面向 Windows 版 Houdini 20.5、21.0 和 22.0（Qt 6）的
纯显示层中文插件。它通过 Houdini 官方 Package 机制加载，不需要安装器，
也不需要单独的中文启动器。仓库中签入的现成 Package 面向 Houdini 22.0；
其他版本必须使用对应版本的 HDK 和 Qt SDK 单独构建，不能混用 DLL。

## 使用方式

1. 关闭 Houdini。
2. 将 `HoudiniChinese.json` 和 `HoudiniChinese` 文件夹复制到：
   `%USERPROFILE%\Documents\houdiniX.Y\packages\`
3. 正常启动 Houdini。菜单栏中的“中/英”可以切换显示语言。

正确的目录结构如下：

```text
Documents\houdiniX.Y\packages\
|-- HoudiniChinese.json
`-- HoudiniChinese\
    |-- HoudiniChineseHook.dll
    |-- HoudiniChinese.ini        （首次运行自动生成）
    |-- MainMenuCommon.xml
    `-- translations\
        |-- dictionary_zh.json
        `-- templates_zh.json
```

## 更新与卸载

更新前先关闭 Houdini，然后用新版本完整覆盖上述 JSON 文件和
`HoudiniChinese` 文件夹。不要混用不同版本的 DLL、菜单文件和词典。

卸载时关闭 Houdini，删除以下两个目标即可，不会创建额外启动器或安装记录：

- `%USERPROFILE%\Documents\houdiniX.Y\packages\HoudiniChinese.json`
- `%USERPROFILE%\Documents\houdiniX.Y\packages\HoudiniChinese\`

## 设计边界

- 只替换绘制和测量阶段使用的显示文本。
- 不修改 Houdini 控件、模型、节点名称、参数值、路径或用户输入。
- 中英文切换只刷新显示缓存，不写回工程数据。
- 启动时会核对编译时与运行时的 HDK API；不一致时保持英文且不安装 Hook。
- 当前实测环境为 Houdini 22.0.368、Windows x64、Qt 6.8.3。

## 版本兼容性

| Houdini | GUI 版本 | 状态 |
|---|---|---|
| 20.5 | Qt 6 | 支持分版本构建；需要 20.5 HDK 和匹配的 Qt 6 SDK |
| 21.0 | Qt 6 | 支持分版本构建；需要 21.0 HDK 和匹配的 Qt 6 SDK |
| 22.0 | Qt 6 | 已在 22.0.368 / Qt 6.8.3 编译和运行验证 |
| 20.5 / 21.0 的 Qt 5 构建 | Qt 5 | 不支持，构建脚本会拒绝 |

每个生成包的 `enable` 表达式只允许目标 `major.minor` 版本加载。即使同一
版本系列的日常构建发生 HDK ABI 变化，DLL 内的精确 API 校验也会阻止 Hook。
私有符号按能力逐项解析；某项符号不存在时只关闭相应显示能力。

## 从源码构建

安装 Visual Studio 2022 C++ Build Tools，并准备与目标 Houdini 完全匹配的
Qt 6 x64 MSVC SDK，然后运行 `source\build.bat`。脚本会自动读取 Houdini
版本和 Qt DLL 版本；也可用 `HFS` 与 `QT6_BASELINE` 显式选择目标。可发布
内容位于 `build\out\package\`；同级 DLL 只是构建产物。

构建输出目录带有专用归属标记。默认输出和矩阵输出可安全重复生成；若通过
`HOUDINI_CHINESE_OUT` 指向一个已经存在的自定义目录，该目录必须是之前由本
项目创建的构建目录，否则脚本会拒绝清理，避免误删其他文件。

本机装有多个 Houdini 版本时，运行 `source\build_matrix.ps1`。脚本会为每个
检测到的 Qt 6 HDK 建立独立输出目录，并跳过缺少匹配 Qt SDK 的版本。由于
HDK ABI 可以在版本间变化，多版本兼容采用“每版本单独二进制”，不生成一个
跨版本通用 DLL。

开发目录按职责划分：

```text
source\                 C++ 插件源码和第三方 Detours 源码
package\                Houdini Package 配置与菜单资源
tools\                  词条提取、粗翻译等开发工具
tests\                  C++ 与 Python 回归测试
translations\           正式词典
translations\drafts\    可加载但尚未审定的翻译草稿
translations\inventory\ 完整库存、缺词表及历史库存归档（Git 忽略）
examples\               Houdini 手工回归测试工程
build\                  编译、测试及本地工具运行环境（Git 忽略）
```

运行 `tests\run.bat` 可执行全部 C++/Python 回归测试。

## 词条库存与开发采集

用 Houdini 自带的 `hython` 运行统一库存提取器：

```text
"%HFS%\bin\hython.exe" tools\extract_houdini_inventory.py
```

它会解析 Houdini 编译 UI、`config/Dialogs`、文本 UI 资源，并通过官方
`hou` API 枚举节点类型、参数模板和 Shelf。完整库存写入
`translations\inventory\houdini_ui_inventory_v2.json`，未命中词条写入
`translations\inventory\houdini_inventory_missing_zh.json`。提取器不把候选
直接提升为正式译文。默认还会合并插件目录中的运行时采集文件；可重复传入
`--runtime-capture <文件>` 合并其他测试会话。

提取完成后运行 `python tools\filter_ui_inventory.py`，会在
`translations\review\` 中生成高优先级 UI、普通 UI、仅运行时待确认、帮助
文本四组词条，以及包含来源和出现次数的 TSV 审核索引。筛选不会修改完整库存。

插件首次运行会在 DLL 旁生成唯一的配置文件 `HoudiniChinese.ini`：

```ini
[Plugin]
version=1

[Hotkey]
shortcut=F3

[Capture]
enabled=false
```

`shortcut` 由插件的快捷键设置窗口维护，保存为可读的单段组合键，例如
`F3` 或 `Ctrl+Shift+L`。组合键只接受 `Ctrl`、`Shift` 和 `Alt`，不接受
`Win`。需要运行时 UI 采集时，将
`Capture/enabled` 改为 `true` 后重启 Houdini；关闭时改回 `false` 并重启。
启用后，统一翻译入口会收集未命中原文，每两秒批量保存到插件目录的
`translations\untranslated_captured.pending.json`。绘制 Hook 本身不执行磁盘
写入。插件不再读取旧的 `hotkeys.json`、`capture.enabled` 或采集环境变量。
草稿词典默认不进入正式构建；需要开发验证时设置
`HOUDINI_CHINESE_INCLUDE_DRAFTS=1`。正式词典缺失或损坏时，插件保持英文，
不会把草稿词典当作正式词典使用。

## 占位符模板词条

动态数字可以使用人工审核的模板词条。模板统一写入
`translations\templates_zh.json` 的 `templates` 对象：

```json
{
  "templates": {
    "Frame {current:int} of {total:int}": "第 {current:int} 帧，共 {total:int} 帧",
    "Progress: {value:percent}": "进度：{value:percent}"
  }
}
```

目前只允许 `int`、`number` 和 `percent` 三种类型；支持符号、小数、规范的
千位分隔、科学计数法以及百分号前的空格。原文和译文的占位符名称、类型必须
完全一致且各出现一次，但译文可以调整顺序。模板必须以固定文字开头，相邻
占位符会被拒绝；字面花括号写成 `{{` 和 `}}`。不支持任意文本、路径、节点名
或参数值占位符。运行时先做普通精确匹配，未命中才尝试模板；模板验证或匹配
失败时保持英文原文。
