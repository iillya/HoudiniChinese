from pathlib import Path
import json,shutil,runpy
root=Path(__file__).resolve().parent.parent
package=root/'build/out-look-fix/package'
for dictionary in (root/'translations').glob('*_zh.json'):
    shutil.copy2(dictionary,package/'HoudiniChinese/translations'/dictionary.name)
config=package/'HoudiniChinese.json'
data=json.loads(config.read_text(encoding='utf-8'))
data['env']=[{'HOUDINI_CHINESE_EXPERIMENT_QT_INLINE':'1'}, {'HOUDINI_CHINESE_EXPERIMENT_LATE_LOOK':'1'}]
config.write_text(json.dumps(data,indent=2),encoding='utf-8')
startup=package/'HoudiniChinese/python3.13libs'
startup.mkdir(parents=True,exist_ok=True)
(startup/'uiready.py').write_text('''# Experimental startup-complete notification. Never changes UI or input.
def _hc_late_look_ready():
    import ctypes
    import json
    import os
    from pathlib import Path
    from PySide6.QtCore import QTimer
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetModuleHandleW.argtypes = [ctypes.c_wchar_p]
    kernel.GetModuleHandleW.restype = ctypes.c_void_p
    handle = kernel.GetModuleHandleW("HoudiniChineseHook.dll")
    if not handle:
        return
    plugin = ctypes.WinDLL("HoudiniChineseHook.dll", handle=handle)
    notify = plugin.HoudiniChineseNotifyUIReady
    notify.argtypes = []
    notify.restype = ctypes.c_int
    directory = os.environ.get("HOUDINI_CHINESE_LATE_LOOK_REPORT_DIR", "")
    if directory:
        plugin.HoudiniChineseEnableHookDiagnostics.argtypes = [ctypes.c_int]
        plugin.HoudiniChineseEnableHookDiagnostics.restype = None
        plugin.HoudiniChineseEnableHookDiagnostics(1)
    accepted = bool(notify())
    if not directory:
        return
    output = Path(directory)
    output.mkdir(parents=True, exist_ok=True)
    (output / "uiready.json").write_text(json.dumps({"pid": os.getpid(), "notify_accepted": accepted}), encoding="utf-8")
    request = plugin.HoudiniChineseRequestHookReport
    request.argtypes = [ctypes.c_wchar_p]
    request.restype = ctypes.c_int
    def report(second):
        request(str(output / ("hooks-%ds.json" % second)))
    for second in (1, 5, 20, 50, 125, 150):
        QTimer.singleShot(second * 1000, lambda second=second: report(second))
    QTimer.singleShot(151000, lambda: plugin.HoudiniChineseEnableHookDiagnostics(0))
_hc_late_look_ready()
''',encoding='utf-8')
create=runpy.run_path(str(root/'tools/create_dist.py'))['create_dist']
archive=create(package,root/'dist','22.0.368')
archive.replace(root/'dist/HoudiniChinese-Houdini-22.0.368-look-fix-experiment.zip')
shutil.copyfile(root/'dist/HoudiniChinese-Houdini-22.0.368-stable-1b60edb.zip',root/'dist/HoudiniChinese-Houdini-22.0.368.zip')
(root/'build/look-fix-runtime/houdini22.0').mkdir(parents=True,exist_ok=True)
print('Prepared self-contained late-look experiment package')
