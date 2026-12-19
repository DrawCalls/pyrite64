/**
* @license MIT
*/
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Project { class Object; class Scene; }

/**
 * Merges the static models inside a group object into as few objects (and draw calls) as possible.
 * The merged geometry is written in world space to a new .glb asset and placed at 0,0,0.
 *
 * Objects are first checked: only enabled, static Model objects without per-object
 * differences can be merged. "Same model" mode merges each set of identical objects
 * (same model, textures/material settings, draw-layer, culling) into one object.
 */
namespace Editor::GroupMerge
{
  /// merged models go to assets/<MERGE_DIR>/
  constexpr const char* MERGE_DIR = "Merged";

  enum class Mode
  {
    PER_MODEL = 0, // one merged object per model (identical textures + settings)
    ALL = 1,       // everything into one object (materials still split into their own draws)
  };

  struct Skipped
  {
    Project::Object *obj{};
    std::string reason{};
  };

  struct Bucket
  {
    std::string label{};        // model name(s)
    std::vector<uint64_t> models{};
    std::vector<Project::Object*> objects{};
    uint32_t materialCount{0};  // distinct materials, each one draw on the N64
    uint32_t triCount{0};
    bool hasCode{false};        // originals keep their Code component
  };

  struct Analysis
  {
    std::vector<Bucket> buckets{};   // will be merged (2+ objects, or 1+ in ALL mode)
    std::vector<Bucket> singles{};   // only one object, nothing to gain
    std::vector<Skipped> skipped{};
    uint32_t drawsBefore{0};
    uint32_t drawsAfter{0};
  };

  struct Settings
  {
    Mode mode{Mode::PER_MODEL};
    bool keepOriginals{false}; // disable instead of delete
  };

  /// Selected/listed objects, without the ones already inside another listed object
  std::vector<Project::Object*> resolveRoots(Project::Scene &scene, const std::vector<uint32_t> &uuids);

  /// Checks the model objects in 'roots' (and below them)
  Analysis analyze(const std::vector<Project::Object*> &roots, Mode mode);

  /**
   * Writes the merged .glb files and (deferred, between frames) places the merged objects
   * and removes/disables the originals. Undo restores the scene (the .glb files stay).
   * @return false + message on error
   */
  /// File name (without .glb) for a merged set, 'name' is the user's base name
  std::string outputName(const std::string &name, const Bucket &bucket, size_t bucketCount);

  bool merge(Project::Scene &scene, const std::vector<Project::Object*> &roots, uint32_t parentUUID,
    const std::string &name, const Settings &settings, std::string &message);

  /// Popup for the children of a group object
  void openPopup(uint32_t groupUUID);
  /// Popup for the current multi-selection, the merged object goes next to it
  void openPopupForSelection();
  void drawPopup();
}
