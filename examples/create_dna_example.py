from pathlib import Path

import hou

hou.hipFile.clear(suppress_save_prompt=True)
obj = hou.node("/obj")
geo = obj.createNode("geo", "Animated_DNA_Helix")
for child in geo.children():
    child.destroy()

source = geo.createNode("python", "Generate_Double_Helix_Curves")
source.parm("python").set(r'''
import hou, math
geo = hou.pwd().geometry()
geo.clear()
steps = 72
turns = 4.0
radius = 2.2
height = 10.0
scale_attrib = geo.addAttrib(hou.attribType.Point, "pscale", 0.16)
color_attrib = geo.addAttrib(hou.attribType.Point, "Cd", (1.0, 1.0, 1.0))
strands = [[], []]
for strand in range(2):
    phase = strand * math.pi
    for i in range(steps):
        u = i / float(steps - 1)
        angle = u * turns * math.tau + phase
        p = geo.createPoint()
        p.setPosition((math.cos(angle) * radius, (u - 0.5) * height,
                       math.sin(angle) * radius))
        p.setAttribValue(scale_attrib, 0.13 + 0.05 * math.sin(angle * 2.0))
        p.setAttribValue(color_attrib,
                         (0.12, 0.55, 1.0) if strand == 0 else (1.0, 0.25, 0.42))
        strands[strand].append(p)
    curve = geo.createPolygon()
    curve.setIsClosed(False)
    for p in strands[strand]:
        curve.addVertex(p)
for i in range(0, steps, 4):
    rung = geo.createPolygon()
    rung.setIsClosed(False)
    rung.addVertex(strands[0][i])
    rung.addVertex(strands[1][i])
''')

smooth = geo.createNode("resample", "Smooth_Curve_Resolution")
smooth.setInput(0, source)
smooth.parm("length").set(0.18)

wire = geo.createNode("polywire", "Create_Glowing_Backbone_Tubes")
wire.setInput(0, smooth)
if wire.parm("radius"):
    wire.parm("radius").set(0.055)

sphere = geo.createNode("sphere", "Nucleotide_Sphere_Source")
sphere.parm("type").set(1)
sphere.parmTuple("rad").set((0.17, 0.17, 0.17))
sphere.parm("rows").set(10)
sphere.parm("cols").set(16)

copy = geo.createNode("copytopoints", "Copy_Nucleotides_Along_Helix")
copy.setInput(0, sphere)
copy.setInput(1, source)

merge = geo.createNode("merge", "Combine_Backbone_And_Nucleotides")
merge.setInput(0, wire)
merge.setInput(1, copy)

normal = geo.createNode("normal", "Recalculate_Smooth_Normals")
normal.setInput(0, merge)

transform = geo.createNode("xform", "Animate_Continuous_Rotation")
transform.setInput(0, normal)
transform.parm("ry").setExpression("$F*1.5", language=hou.exprLanguage.Hscript)

output = geo.createNode("null", "OUTPUT_ANIMATED_DNA")
output.setInput(0, transform)
output.setDisplayFlag(True)
output.setRenderFlag(True)

source.setColor(hou.Color((0.25, 0.55, 0.95)))
for node in (smooth, wire, sphere, copy):
    node.setColor(hou.Color((0.60, 0.35, 0.85)))
for node in (merge, normal, transform, output):
    node.setColor(hou.Color((0.20, 0.75, 0.50)))

geo.layoutChildren()
geo.setDisplayFlag(True)

camera = obj.createNode("cam", "DNA_Presentation_Camera")
camera.parmTuple("t").set((12, 3, 12))
camera.parmTuple("r").set((-8, 42, 0))

key = obj.createNode("hlight", "Blue_Key_Light")
key.parmTuple("t").set((7, 9, 7))
fill = obj.createNode("hlight", "Red_Rim_Light")
fill.parmTuple("t").set((-7, 2, -5))
obj.layoutChildren()

hou.playbar.setFrameRange(1, 240)
hou.playbar.setPlaybackRange(1, 240)
hou.setFrame(1)
hou.hipFile.save(str(Path(__file__).resolve().with_name("animated_dna_helix_test.hip")))
