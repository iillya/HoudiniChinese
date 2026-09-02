# HoudiniChinese

HoudiniChinese 是面向 Houdini 22.0 的纯显示层中文插件。它通过 Houdini
官方 Package 机制加载，不需要安装器，也不需要单独的中文启动器。

## 使用方式

1. 关闭 Houdini。
2. 将 `HoudiniChinese.json` 和 `HoudiniChinese` 文件夹复制到：
   `%USERPROFILE%\Documents\houdini22.0\packages\`
3. 正常启动 Houdini。菜单栏中的“中/英”可以切换显示语言。

正确的目录结构如下：

```text
Documents\houdini22.0\packages\
|-- HoudiniChinese.json
`-- HoudiniChinese\
    |-- HoudiniChineseHook.dll
    |-- MainMenuCommon.xml
    `-- translations\
        `-- dictionary_zh.json
```

## 更新与卸载

更新前先关闭 Houdini，然后用新版本完整覆盖上述 JSON 文件和
`HoudiniChinese` 文件夹。不要混用不同版本的 DLL、菜单文件和词典。

卸载时关闭 Houdini，删除以下两个目标即可，不会创建额外启动器或安装记录：

- `%USERPROFILE%\Documents\houdini22.0\packages\HoudiniChinese.json`
- `%USERPROFILE%\Documents\houdini22.0\packages\HoudiniChinese\`

## 设计边界

- 只替换绘制和测量阶段使用的显示文本。
- 不修改 Houdini 控件、模型、节点名称、参数值、路径或用户输入。
- 中英文切换只刷新显示缓存，不写回工程数据。
- 当前验证环境为 Houdini 22.0.368、Windows x64、Qt 6.8.3。

## 从源码构建

安装 Visual Studio 2022 C++ Build Tools，并准备与 Houdini ABI 兼容的
Qt 6 x64 MSVC SDK，然后运行 `source\build.bat`。可发布内容位于
`build\out\package\`；`build\out\HoudiniChineseHook.dll` 只是构建产物。
