/**
* @license MIT
*/
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "json.hpp"
#include "glm/vec2.hpp"
#include "glm/vec3.hpp"
#include "glm/vec4.hpp"

/**
 * Minimal binary glTF (.glb) writer for static meshes.
 * Supports: positions, normals, vertex colors, one UV set, external PNG textures
 * and material extras (used to embed fast64 material data for the tiny3d importer).
 */
namespace Utils::Glb
{
  struct Material
  {
    std::string name{};
    glm::vec4 baseColor{1.0f};  // linear
    std::string texUri{};       // relative path to a PNG, empty = untextured
    nlohmann::json extras{};    // written as 'extras' if not null
  };

  struct Primitive
  {
    int material{-1};
    std::vector<glm::vec3> pos{};
    std::vector<glm::vec3> norm{};
    std::vector<glm::vec4> color{}; // linear, optional
    std::vector<glm::vec2> uv{};    // optional
    std::vector<uint32_t> indices{};
  };

  struct Mesh
  {
    std::string name{};
    glm::vec3 translation{0.0f};
    std::vector<Primitive> prims{};
  };

  std::vector<uint8_t> write(const std::vector<Mesh> &meshes, const std::vector<Material> &materials);

  /// Percent-encodes characters that are not allowed in a glTF URI (spaces etc.)
  std::string encodeUri(const std::string &path);

  /**
   * fast64-style material data ('extras.f3d_mat') understood by the tiny3d glTF importer.
   * Untextured: shade color only. Textured: TEX0 * SHADE, wrapping, bilinear.
   * Vertex colors carry the face color in both cases.
   */
  nlohmann::json fast64Material(const std::string &texRelPath, int texWidth, int texHeight);
}
