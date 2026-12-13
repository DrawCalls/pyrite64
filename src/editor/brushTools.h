/**
* @license MIT
*/
#pragma once
#include <functional>
#include <memory>
#include <string>
#include "glm/vec3.hpp"

namespace Project { class Object; class Scene; namespace Component { struct Entry; } }

/**
 * Builder brushes: quick level blockout shapes inside the editor.
 * Brushes are editor-only, "Bake" turns them into a regular .glb model asset
 * (which then builds into the ROM and can be refined in Blender).
 */
namespace Editor::BrushTools
{
  constexpr int COMP_ID_BRUSH = 16;
  constexpr int COMP_ID_MODEL = 1;
  constexpr int COMP_ID_COLL_MESH = 4;
  constexpr int COMP_ID_BRUSH_BAKE = 17;

  float getGridSize();
  void setGridSize(float size);
  float snap(float v);
  glm::vec3 snap(const glm::vec3 &v);

  /// Brush component of an object, nullptr if it has none
  Project::Component::Entry* getBrushComp(Project::Object &obj);

  /// Creates a new brush object, centered at 'pos' (snapped to the grid) and selects it
  std::shared_ptr<Project::Object> createBrush(Project::Scene &scene, int shape, const glm::vec3 &pos);

  /**
   * Moves an object's scale into its brush size (scale becomes 1).
   * Brushes keep unit scale so UV tiling, snapping and the bake stay in meters.
   * @return true if anything changed
   */
  bool foldScale(Project::Object &obj);

  struct BakeSettings
  {
    std::string name{"blockout"};
    bool selectedOnly{false};
    bool placeObject{true};
    bool addCollision{true};
  };

  struct BakeResult
  {
    bool success{false};
    std::string message{};
    std::string path{};
    uint32_t brushCount{0};
    uint32_t triCount{0};
  };

  /**
   * Bakes brushes into assets/<name>.glb, in world space (pivot at the world origin).
   * The asset reload and object placement happen deferred (between frames),
   * 'onDone' runs after that.
   */
  BakeResult bake(Project::Scene &scene, const BakeSettings &settings, std::function<void()> onDone = {});

  /**
   * Called before a build: re-bakes the brushes of the loaded scene into every
   * "Brush Bake Output" object with "Bake on Build" set. If the scene has brushes but
   * was never baked, it bakes them once and places the model + collision.
   * @return true if 'continueBuild' was deferred (call it yourself on false)
   */
  bool bakeBeforeBuild(std::function<void()> continueBuild);

  /// Baked brush models are hidden in the viewport (unless enabled), so they don't overlap the brushes
  bool isHiddenInEditor(Project::Object &obj);

  /// Default bake name for a scene
  std::string defaultBakeName(Project::Scene &scene);

  /// Re-enables all brush components that were hidden (e.g. by a bake)
  void showAllBrushes(Project::Scene &scene);

  /// Opens the bake dialog (drawn by drawBakePopup)
  void openBakePopup();
  void drawBakePopup();
}
