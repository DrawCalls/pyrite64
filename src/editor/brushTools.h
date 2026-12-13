/**
* @license MIT
*/
#pragma once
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
    bool disableBrushes{true};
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

  BakeResult bake(Project::Scene &scene, const BakeSettings &settings);

  /// Re-enables all brush components that were hidden (e.g. by a bake)
  void showAllBrushes(Project::Scene &scene);

  /// Opens the bake dialog (drawn by drawBakePopup)
  void openBakePopup();
  void drawBakePopup();
}
