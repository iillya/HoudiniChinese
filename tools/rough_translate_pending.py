"""Fill the pending Houdini dictionary with a resumable machine-translation draft.

This deliberately writes only the draft dictionary.  It does not promote
entries into the production dictionary and does not affect coverage-marker mode.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_INPUT = ROOT / "translations" / "drafts" / "dictionary_rough_zh.json"
# Longest phrases win.  Product names and API/network acronyms intentionally stay
# in English because translating them makes Houdini documentation harder to use.
GLOSSARY = {
    "Geometry Spreadsheet": "几何体电子表格",
    "High Quality Lighting": "高质量照明",
    "Construction Plane": "构造平面",
    "Reference Plane": "参考平面",
    "Material Palette": "材质面板",
    "Network Editor": "网络编辑器",
    "Point Attributes": "点属性",
    "Primitive Attributes": "图元属性",
    "Render Node": "渲染节点",
    "Display Node": "显示节点",
    "Scene View": "场景视图",
    "Primitive Hulls": "图元外壳",
    "Frame Range": "帧范围",
    "Pixel Range": "像素范围",
    "Cook and Reload": "计算并重新加载",
    "Last Cook Time": "上次计算时间",
    "Total Cooks": "计算总次数",
    "Keyframe": "关键帧",
    "Stencil": "模板",
    "Desktop": "桌面",
    "Preview": "预览",
    "Plane": "平面",
    "Take": "镜头",
    "Viewport": "视口",
    "Geometry": "几何体",
    "Primitive": "图元",
    "Primitives": "图元",
    "Vertices": "顶点",
    "Vertex": "顶点",
    "Normals": "法线",
    "Normal": "法线",
    "Attributes": "属性",
    "Attribute": "属性",
    "Parameters": "参数",
    "Parameter": "参数",
    "Selection": "选择",
    "Transform": "变换",
    "Translate": "位移",
    "Rotate": "旋转",
    "Scale": "缩放",
    "Rendering": "渲染",
    "Render": "渲染",
    "Cooking": "计算",
    "Cook": "计算",
    "Reload": "重新加载",
    "Display": "显示",
    "Network": "网络",
    "Material": "材质",
    "Shader": "着色器",
    "Texture": "纹理",
    "Simulation": "模拟",
    "Solver": "解算器",
    "Constraint": "约束",
    "Animation": "动画",
    "Channel": "通道",
    "Camera": "相机",
    "Object": "对象",
    "Surface": "曲面",
    "Volume": "体积",
    "Voxel": "体素",
    "Curve": "曲线",
    "Points": "点",
    "Point": "点",
    "Node": "节点",
    "Layer": "图层",
    "Cache": "缓存",
    "Shelf": "工具架",
    "Panel": "面板",
    "Pane": "窗格",
    "Light": "灯光",
    "Group": "组",
    "File": "文件",
    "Path": "路径",
    "Select": "选择",
    "Show": "显示",
    "Hide": "隐藏",
    "Tool": "工具",
}

PRESERVE = (
    "SideFX", "Houdini", "Solaris", "Karma", "Mantra", "VEX", "Python",
    "Rust", "Cargo", "vcpkg", "pkg-config", "API", "APIs",
    "OpenGL", "Vulkan", "USD", "HDA", "FBX", "glTF", "SOP", "DOP",
    "VOP", "CHOP", "COP", "LOP", "TOP", "ROP", "Qt",
)

# These are implementation artefacts rather than user-facing UI.  Leaving them
# empty is safer than manufacturing misleading translations.
CODE_LIKE = re.compile(
    r"(^[A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)+$)"
    r"|(^[A-Z][A-Z0-9_]{3,}$)"
    r"|(^[A-Z][A-Z0-9_]+\s*\()"
    r"|(^R\"\()"
    r"|(\b[A-Z][A-Z0-9_]+_LABEL\b)"
    r"|(``|:pep:`|^TODO:)"
    r"|(^\s*(?:class|struct|enum|typedef|constexpr|namespace)\s+)",
)


TERMS = sorted(
    [(term, value) for term, value in GLOSSARY.items()]
    + [(term, term) for term in PRESERVE],
    key=lambda pair: len(pair[0]),
    reverse=True,
)


TERM_LOOKUP = {term.casefold(): value for term, value in TERMS}
TERM_SPLITTER = re.compile(
    "(" + "|".join(
        rf"(?<![A-Za-z0-9_]){re.escape(term)}(?![A-Za-z0-9_])"
        for term, _ in TERMS
    ) + ")",
    re.IGNORECASE,
)


def rough_translate(text: str, translator) -> str:
    """Translate around protected terms instead of passing fragile placeholders."""
    pieces = TERM_SPLITTER.split(text)
    output: list[str] = []
    for piece in pieces:
        if not piece:
            continue
        replacement = TERM_LOOKUP.get(piece.casefold())
        if replacement is not None:
            output.append(replacement)
        elif re.search(r"[A-Za-z]", piece):
            leading = " " if piece[:1].isspace() else ""
            trailing = " " if piece[-1:].isspace() else ""
            output.append(leading + translator.translate(piece.strip()) + trailing)
        else:
            output.append(piece)
    result = "".join(output)
    result = re.sub(r"[ \t]+", " ", result)
    result = re.sub(r"\s+([,.;:!?，。；：！？])", r"\1", result)
    return result.strip()


def atomic_save(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", newline="\n", delete=False,
                dir=path.parent, prefix=f".{path.name}.", suffix=".tmp") as stream:
            temporary = Path(stream.name)
            stream.write(json.dumps(data, ensure_ascii=False, indent=2) + "\n")
        os.replace(temporary, path)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--checkpoint", type=int, default=100)
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--reset", action="store_true")
    args = parser.parse_args()
    if args.checkpoint < 1:
        parser.error("--checkpoint must be at least 1")
    if args.limit < 0:
        parser.error("--limit cannot be negative")

    try:
        from argostranslate import translate
    except ImportError as error:
        raise RuntimeError("Argos Translate is not installed") from error

    data = json.loads(args.input.read_text(encoding="utf-8"))
    entries: dict[str, str] = data["translations"]
    if args.reset:
        for english in entries:
            entries[english] = ""
    else:
        # A previous interrupted/older rough pass may have translated source-code
        # fragments.  Remove them before resuming so they cannot enter review.
        for english in entries:
            if CODE_LIKE.search(english):
                entries[english] = ""
    translator = translate.get_translation_from_codes("en", "zh")
    if translator is None:
        raise RuntimeError("Argos en->zh package is not installed")

    completed = skipped = processed = 0
    for english, current in entries.items():
        if current:
            completed += 1
            continue
        if CODE_LIKE.search(english):
            skipped += 1
            continue
        chinese = rough_translate(english, translator)
        if chinese:
            entries[english] = chinese
            completed += 1
        else:
            skipped += 1
        processed += 1
        if processed % args.checkpoint == 0:
            atomic_save(args.input, data)
            print(f"processed={processed} filled={completed} skipped={skipped}", flush=True)
        if args.limit and processed >= args.limit:
            break

    atomic_save(args.input, data)
    print(f"done processed={processed} filled={completed} skipped={skipped}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
