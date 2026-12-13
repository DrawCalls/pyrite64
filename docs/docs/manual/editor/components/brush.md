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

**Build > Bake Brushes...** (or the viewport brush menu) writes all, or only the selected, brushes into
`assets/<name>.glb`. Baking again with the same name updates the existing model.

- All brushes are merged into one mesh, with one material per texture and color.
- The model's pivot is at the bottom center of all brushes, snapped to the grid.
- Optionally an object with a static Model and a Collision-Mesh is placed in the scene (only the first time).
- Optionally the baked brushes are hidden. "Show All Brushes" in the viewport brush menu brings them back.

The `.glb` contains fast64 material data, so it imports directly into Pyrite64.
When you refine it in Blender, set up fast64 materials before exporting again
(with "Include > Custom Properties" enabled), as for any other model.

```{note}
N64 texture coordinates are limited to roughly 1024 texels per face.
The bake warns in the log if a face goes beyond that; increase the tile size or split the brush.
```
