/**
* @license MIT
*/
#pragma once
#include <cstdint>
#include <vector>
#include "glm/vec2.hpp"
#include "glm/vec3.hpp"
#include "glm/vec4.hpp"
#include "glm/mat4x4.hpp"

/**
 * Geometry for builder brushes (level blockout shapes).
 * Pure math, no editor/renderer dependencies, so it can be unit-tested and
 * shared between the viewport preview and the .glb bake.
 *
 * All shapes are centered on the origin and fill the box [-size/2, size/2].
 * Polygons are wound counter-clockwise when looked at from outside (glTF convention).
 */
namespace Utils::BrushGeo
{
  enum Shape : int
  {
    SHAPE_BOX = 0,
    SHAPE_WEDGE,
    SHAPE_CYLINDER,
    SHAPE_STAIRS,
    SHAPE_COUNT
  };

  constexpr int SIDES_MIN = 3;
  constexpr int SIDES_MAX = 64;
  constexpr int STEPS_MIN = 1;
  constexpr int STEPS_MAX = 64;

  struct Params
  {
    int shape{SHAPE_BOX};
    glm::vec3 size{1.0f, 1.0f, 1.0f};
    int sides{8};  // cylinder
    int steps{4};  // stairs
  };

  // Per-face surface, indexed by the shape's face slots (see faceName)
  struct FaceSurface
  {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f}; // gamma space, like the color pickers
    uint64_t texUUID{0};                      // 0 = untextured
    glm::vec2 tileSize{1.0f, 1.0f};           // meters covered by one texture repeat
    glm::vec2 offset{0.0f, 0.0f};             // in texture repeats

    bool operator==(const FaceSurface &) const = default;
  };

  // Convex (or star-shaped around vertex 0) polygon, fanned from vertex 0
  struct Poly
  {
    int face{0};
    glm::vec3 normal{0,1,0};
    std::vector<glm::vec3> verts{};
  };

  struct Vert
  {
    glm::vec3 pos{};
    glm::vec3 norm{};
    glm::vec2 uv{}; // in texture repeats, shifted per polygon to stay close to 0
  };

  struct Tri
  {
    Vert v[3]{};
    int face{0};
  };

  const char* shapeName(int shape);
  int faceCount(int shape);
  const char* faceName(int shape, int face);

  /// Clamps size/sides/steps into valid ranges
  Params sanitize(const Params &p);

  std::vector<Poly> generatePolys(const Params &p);

  /**
   * Triangulates polygons and computes world-aligned planar UVs.
   * @param polys output of generatePolys (local space)
   * @param faces surface per face slot (missing slots use defaults)
   * @param toOut matrix applied to positions/normals of the output triangles
   * @param toUV matrix giving the space the UVs are projected in (usually world)
   */
  std::vector<Tri> triangulate(
    const std::vector<Poly> &polys,
    const std::vector<FaceSurface> &faces,
    const glm::mat4 &toOut,
    const glm::mat4 &toUV
  );

  /// Number of triangles a brush produces (for poly budget display)
  uint32_t triangleCount(const Params &p);
}
