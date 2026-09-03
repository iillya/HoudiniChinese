from pathlib import Path

import hou

hou.hipFile.clear(suppress_save_prompt=True)
obj = hou.node("/obj")

geo = obj.createNode("geo", "Procedural_City_Complex_Test")
for child in geo.children():
    child.destroy()

grid = geo.createNode("grid", "Ground_Layout_Grid")
grid.parm("sizex").set(16)
grid.parm("sizey").set(16)
grid.parm("rows").set(9)
grid.parm("cols").set(9)

scatter = geo.createNode("scatter", "Building_Location_Points")
scatter.setInput(0, grid)
scatter.parm("npts").set(55)

box = geo.createNode("box", "Building_Base_Geometry")
box.parmTuple("size").set((0.65, 2.5, 0.65))
box.parmTuple("t").set((0, 1.25, 0))

copy = geo.createNode("copytopoints", "Copy_Buildings_To_Points")
copy.setInput(0, box)
copy.setInput(1, scatter)

ground = geo.createNode("box", "Ground_Foundation")
ground.parmTuple("size").set((18, 0.25, 18))
ground.parmTuple("t").set((0, -0.125, 0))

roads = geo.createNode("grid", "Road_Surface_Source")
roads.parm("sizex").set(18)
roads.parm("sizey").set(2)

road_xform = geo.createNode("xform", "Rotate_Cross_Road")
road_xform.setInput(0, roads)
road_xform.parm("ry").set(90)

road_merge = geo.createNode("merge", "Combine_Road_Surfaces")
road_merge.setInput(0, roads)
road_merge.setInput(1, road_xform)

city_merge = geo.createNode("merge", "Assemble_City_Geometry")
city_merge.setInput(0, ground)
city_merge.setInput(1, copy)
city_merge.setInput(2, road_merge)

color = geo.createNode("color", "Preview_Display_Color")
color.setInput(0, city_merge)
color.parmTuple("color").set((0.18, 0.42, 0.72))

normal = geo.createNode("normal", "Generate_Surface_Normals")
normal.setInput(0, color)

subdivide = geo.createNode("subdivide", "Optional_Smooth_Preview")
subdivide.setInput(0, normal)
subdivide.bypass(True)

quality_switch = geo.createNode("switch", "Choose_Final_Quality")
quality_switch.setInput(0, normal)
quality_switch.setInput(1, subdivide)
quality_switch.parm("input").set(0)

output = geo.createNode("null", "OUTPUT_PROCEDURAL_CITY")
output.setInput(0, quality_switch)
output.setDisplayFlag(True)
output.setRenderFlag(True)

for node in (grid, scatter, box, copy):
    node.setColor(hou.Color((0.35, 0.55, 0.85)))
for node in (ground, roads, road_xform, road_merge):
    node.setColor(hou.Color((0.55, 0.45, 0.30)))
for node in (city_merge, color, normal, subdivide, quality_switch, output):
    node.setColor(hou.Color((0.30, 0.70, 0.45)))

geo.layoutChildren()

camera = obj.createNode("cam", "Render_Camera_Main")
camera.parmTuple("t").set((18, 14, 18))
camera.parmTuple("r").set((-28, 42, 0))

light = obj.createNode("hlight", "Key_Light_Softbox")
light.parmTuple("t").set((6, 12, 8))

obj.layoutChildren()
hou.hipFile.save(str(Path(__file__).resolve().with_name("complex_procedural_city_test.hip")))
