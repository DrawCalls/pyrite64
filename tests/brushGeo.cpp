/**
* @license MIT
*/
#include "doctest/doctest.h"

#include <cmath>
#include <map>
#include <cstring>
#include "utils/brushGeo.h"
#include "utils/glbWriter.h"
#include "glm/geometric.hpp"

using namespace Utils::BrushGeo;

namespace
{
  // signed volume via the divergence theorem, positive if all triangles face outwards
  float signedVolume(const std::vector<Tri> &tris) {
    float vol = 0.0f;
    for(auto &t : tris) {
      vol += glm::dot(t.v[0].pos, glm::cross(t.v[1].pos, t.v[2].pos)) / 6.0f;
    }
    return vol;
  }

  // every edge must be shared by exactly one other triangle going the opposite way
  bool isClosed(const std::vector<Tri> &tris) {
    auto key = [](glm::vec3 p) {
      return std::make_tuple(std::lround(p.x * 1000), std::lround(p.y * 1000), std::lround(p.z * 1000));
    };
    std::map<std::pair<decltype(key({})), decltype(key({}))>, int> edges{};
    for(auto &t : tris) {
      for(int i=0; i<3; ++i) {
        edges[{key(t.v[i].pos), key(t.v[(i+1)%3].pos)}]++;
      }
    }
    for(auto &[e, count] : edges) {
      if(count != 1)return false;
      auto it = edges.find({e.second, e.first});
      if(it == edges.end() || it->second != 1)return false;
    }
    return true;
  }

  std::vector<Tri> makeTris(const Params &p) {
    return triangulate(generatePolys(p), {}, glm::mat4{1.0f}, glm::mat4{1.0f});
  }
}

TEST_SUITE("BrushGeo")
{
  TEST_CASE("triangle counts match the generated geometry")
  {
    for(int shape=0; shape<SHAPE_COUNT; ++shape) {
      for(int n : {3, 4, 7}) {
        Params p{.shape = shape, .size = {2, 3, 4}, .sides = n, .steps = n};
        CHECK(makeTris(p).size() == triangleCount(p));
      }
    }
  }

  TEST_CASE("shapes are closed and wound outwards")
  {
    for(int shape=0; shape<SHAPE_COUNT; ++shape) {
      Params p{.shape = shape, .size = {2, 3, 4}, .sides = 6, .steps = 5};
      auto tris = makeTris(p);
      CAPTURE(shapeName(shape));
      CHECK(isClosed(tris));
      CHECK(signedVolume(tris) > 0.0f);

      // winding agrees with the flat normal of every triangle
      for(auto &t : tris) {
        glm::vec3 n = glm::cross(t.v[1].pos - t.v[0].pos, t.v[2].pos - t.v[0].pos);
        CHECK(glm::dot(n, t.v[0].norm) > 0.0f);
      }
    }
  }

  TEST_CASE("volumes")
  {
    glm::vec3 s{2, 3, 4};
    CHECK(signedVolume(makeTris({.shape = SHAPE_BOX, .size = s})) == doctest::Approx(24.0f));
    CHECK(signedVolume(makeTris({.shape = SHAPE_WEDGE, .size = s})) == doctest::Approx(12.0f));
    // stairs: 4 steps fill 1+2+3+4 of 16 cells
    CHECK(signedVolume(makeTris({.shape = SHAPE_STAIRS, .size = s, .steps = 4})) == doctest::Approx(24.0f * 10.0f / 16.0f));
    // 4-sided cylinder: axis aligned square inscribed in the ellipse -> half the box volume
    CHECK(signedVolume(makeTris({.shape = SHAPE_CYLINDER, .size = s, .sides = 4})) == doctest::Approx(12.0f));
  }

  TEST_CASE("world-aligned UVs tile per meter and stay small")
  {
    std::vector<FaceSurface> faces(6);
    for(auto &f : faces)f.tileSize = {1.0f, 1.0f};
    glm::mat4 farAway{1.0f};
    farAway[3] = glm::vec4{1000.5f, 0.0f, -2000.0f, 1.0f};

    auto tris = triangulate(generatePolys({.shape = SHAPE_BOX, .size = {2, 2, 2}}), faces, glm::mat4{1.0f}, farAway);
    for(auto &t : tris) {
      glm::vec2 uvMin{INFINITY}, uvMax{-INFINITY};
      for(auto &v : t.v) { uvMin = glm::min(uvMin, v.uv); uvMax = glm::max(uvMax, v.uv); }
      // whole repeats are shifted away, a 2m face spans 2 repeats
      CHECK(uvMin.x >= 0.0f); CHECK(uvMin.y >= 0.0f);
      CHECK(uvMax.x <= 3.0f); CHECK(uvMax.y <= 3.0f);
    }
  }

  TEST_CASE("sanitize clamps bad input")
  {
    auto p = sanitize({.shape = 99, .size = {-2, 0, NAN}, .sides = 1, .steps = 1000});
    CHECK(p.shape == SHAPE_COUNT-1);
    CHECK(p.size.x == doctest::Approx(2.0f));
    CHECK(p.size.y > 0.0f);
    CHECK(p.size.z == doctest::Approx(1.0f));
    CHECK(p.sides == SIDES_MIN);
    CHECK(p.steps == STEPS_MAX);
  }
}

TEST_SUITE("GlbWriter")
{
  TEST_CASE("writes a valid glb container")
  {
    Utils::Glb::Primitive prim{.material = 0};
    prim.pos = {{0,0,0}, {1,0,0}, {0,1,0}};
    prim.norm = {{0,0,1}, {0,0,1}, {0,0,1}};
    prim.color = {{1,1,1,1}, {1,1,1,1}, {1,1,1,1}};
    prim.uv = {{0,0}, {1,0}, {0,1}};
    prim.indices = {0, 1, 2};

    Utils::Glb::Material mat{.name = "mat", .texUri = "tex dir/a.png"};
    mat.extras = Utils::Glb::fast64Material("tex dir/a.png", 32, 64);

    auto glb = Utils::Glb::write({{.name = "mesh", .prims = {prim}}}, {mat});

    REQUIRE(glb.size() > 20);
    uint32_t magic, version, length, jsonLen;
    memcpy(&magic, glb.data(), 4);
    memcpy(&version, glb.data() + 4, 4);
    memcpy(&length, glb.data() + 8, 4);
    memcpy(&jsonLen, glb.data() + 12, 4);
    CHECK(magic == 0x46546C67);
    CHECK(version == 2);
    CHECK(length == glb.size());
    CHECK(jsonLen % 4 == 0);

    auto doc = nlohmann::json::parse(std::string{(const char*)glb.data() + 20, jsonLen});
    CHECK(doc["images"][0]["uri"] == "tex%20dir/a.png");
    CHECK(doc["meshes"][0]["primitives"][0]["attributes"].contains("COLOR_0"));
    CHECK(doc["accessors"][0]["max"][0] == 1.0f);

    auto &f3d = doc["materials"][0]["extras"]["f3d_mat"];
    CHECK(f3d["tex0"]["tex"]["name"] == "tex dir/a.png");
    CHECK(f3d["tex0"]["S"]["mask"] == 5);
    CHECK(f3d["tex0"]["T"]["mask"] == 6);
    CHECK(f3d["combiner1"]["A"] == 1); // TEX0
    CHECK(f3d["combiner2"]["C"] == 4); // SHADE

    uint32_t binLen;
    memcpy(&binLen, glb.data() + 20 + jsonLen, 4);
    CHECK(binLen == doc["buffers"][0]["byteLength"]);
  }
}
