# Brush (Blockout)

Builder brushes for quickly blocking out levels, similar to brushes in Hammer or Unreal.\
Brushes are **editor-only**: they are not written into the ROM directly.
Use **Bake Brushes** to turn them into a regular `.glb` model asset, which then builds into the ROM
like any other model and can be opened in Blender for further work.

## Creating brushes

Use the brush button (cube icon) in the 3D viewport toolbar and pick a shape.
The brush is placed at the view's focus point, aligned to the brush grid.
The same menu sets the **grid size** (also used by Ctrl-snapped moving) and opens the bake dialog.

To resize a brush, select it and switch to the **Scale** tool:
the brush shows box handles on its corners and edges.
Dragging a handle moves that side only and snaps the size to the grid.
When you release, the scale is moved into the brush's size, so brushes always keep a scale of 1.

## Options

| Option | Description |
|--------|-------------|
| **Shape** | Box, Wedge (ramp rising towards -Z), Cylinder (upright, N sides) or Stairs (rising towards -Z). |
| **Size** | Size of the brush in meters. The brush is centered on the object's position. |
| **Sides** | Cylinder only, number of sides (3 - 64). |
| **Steps** | Stairs only, number of steps (1 - 64). |
| **Triangles** | How many triangles the brush adds after baking, to keep an eye on the N64 budget. |
| **Snap to Grid** | Rounds size and position so all faces lie on grid lines. |

### Faces

Pick a single face or "All Faces" to edit. With "All Faces", only the value you change is applied to every face.

| Option | Description |
|--------|-------------|
| **Color** | Face color, baked into vertex colors. |
| **Texture** | Optional texture. Use power-of-two sizes so it can repeat on N64. |
| **Tile Size (m)** | World size of one texture repeat. Textures are projected world-aligned, so neighboring brushes line up. |
| **Offset** | Texture offset, in repeats. |

## Baking

Brushes are turned into a model ("baked") so they can be played in the ROM, with collision.
The brushes themselves always stay in the scene, so you can keep moving them around.

**Bake on build:** when you build (or Build & Run / Upload to SC64) a scene with brushes, they are baked automatically first.
The first time, this creates `assets/blockout/<scene>.glb` and places a "Blockout" object with a static Model,
a Collision-Mesh and a **Brush Bake Output** component. After that, every build re-bakes into the same model.
So the loop is simply: move brushes, press Build & Run.

**Manual bake:** **Build > Bake Brushes...** (or the viewport brush menu) bakes all, or only the selected,
brushes into `assets/<name>.glb`, e.g. to get a file for Blender without building.

- The model is in world space (pivot at the world origin), so it lines up with the brushes and with your level in Blender.
- All brushes are merged into one mesh, with one material per texture and color.
- Baking again with the same name updates the existing model, the placed object is only created once.

### Brush Bake Output

| Option | Description |
|--------|-------------|
| **Bake on Build** | Re-bake the scene's brushes into this model before every build. Off for bakes of selected brushes only. |
| **Show in Editor** | Off by default: the baked model is hidden in the viewport so it doesn't overlap the brushes (it is still built into the ROM). |
| **Bake Now** | Re-bakes immediately. |

The `.glb` contains fast64 material data, so it imports directly into Pyrite64.
When you refine it in Blender, set up fast64 materials before exporting again
(with "Include > Custom Properties" enabled), as for any other model.

```{note}
N64 texture coordinates are limited to roughly 1024 texels per face.
The bake warns in the log if a face goes beyond that; increase the tile size or split the brush.
```
