"""Compile and run the retained core regressions against the chosen Qt SDK."""
import json
import os
from pathlib import Path
import subprocess
import time


def main():
    root = Path(__file__).resolve().parents[1]
    output = root / "build/tests/core"
    output.mkdir(parents=True, exist_ok=True)
    qt = Path(os.environ["QT6_BASELINE"])
    results = []
    started = time.monotonic()
    for source in sorted((root / "tests/core").glob("*_test.cpp")):
        exe = output / (source.stem + ".exe")
        command = ["cl", "/nologo", "/O2", "/MD", "/W4", "/WX", "/EHsc",
                   "/std:c++20", "/Zc:__cplusplus", "/permissive-", "/utf-8",
                   "/DWIN32", "/D_WIN32_WINNT=0x0600", "/DNOMINMAX",
                   "/DWIN32_LEAN_AND_MEAN", "/DQT_NO_KEYWORDS", "/DQT_WIDGETS_LIB", "/DQT_GUI_LIB",
                   "/I" + str(qt / "include"), str(source),
                   "/Fo:" + str(output / (source.stem + ".obj")), "/Fe:" + str(exe),
                   "/link", "/LIBPATH:" + str(qt / "lib"), "Qt6Core.lib", "Qt6Gui.lib",
                   "Qt6Widgets.lib", "Qt6Test.lib", "user32.lib", "psapi.lib"]
        log = ""
        status = "passed"
        try:
            compiled = subprocess.run(command, cwd=root, capture_output=True, timeout=90)
            log += (compiled.stdout + compiled.stderr).decode("utf-8", errors="replace")
            if compiled.returncode:
                status = "compile_failed"
            else:
                args = [str(exe)]
                if source.stem == "translation_json_test":
                    args.extend(str(p) for p in sorted((root / "source/translations").glob("*_zh.json")))
                tested = subprocess.run(args, cwd=root, capture_output=True, timeout=60)
                log += (tested.stdout + tested.stderr).decode("utf-8", errors="replace")
                if tested.returncode:
                    status = "test_failed"
        except subprocess.TimeoutExpired as error:
            status = "timeout"
            log += str(error)
        (output / (source.stem + ".log")).write_text(log, encoding="utf-8")
        results.append({"name": source.stem, "status": status})
        print(source.stem + ": " + status, flush=True)
    summary = {"elapsed_seconds": time.monotonic() - started, "results": results}
    (output / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    return 0 if results and all(r["status"] == "passed" for r in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
