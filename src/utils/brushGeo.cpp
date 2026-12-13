/**
* @license MIT
*/
#include "brushGeo.h"

#include <algorithm>
#include <cmath>
#include "glm/common.hpp"
#include "glm/geometric.hpp"
#include "glm/exponential.hpp"
#include "glm/mat3x3.hpp"
#include "glm/matrix.hpp"

namespace Utils::BrushGeo
{
  namespace
  {
    constexpr float PI = 3.14159265358979f;

    constexpr const char* FACES_BOX[]      {"Right (+X)", "Left (-X)", "Top (+Y)", "Bottom (-Y)", "Front (+Z)", "Back (-Z)"};
    constexpr const char* FACES_WEDGE[]    {"Slope", "Bottom", "Back (-Z)", "Left (-X)", "Right (+X)"};
    constexpr const char* FACES_CYLINDER[] {"Sides", "Top", "Bottom"};
    constexpr const char* FACES_STAIRS[]   {"Treads", "Risers", "Bottom", "Back (-Z)", "Left (-X)", "Right (+X)"};

    // Newell's method, robust for any planar polygon
    glm::vec3 polyNormal(const std::vector<glm::vec3> &v) {
      glm::vec3 n{0.0f};
      for(size_t i=0; i<v.size(); ++i) {
        const auto &a = v[i];
        const auto &b = v[(i+1) % v.size()];
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
      }
      float len = glm::length(n);
      return len > 1e-12f ? n / len : glm::vec3{0,1,0};
    }

    // Adds a polygon, flipping the winding if it doesn't face along 'outDir'
    void addPoly(std::vector<Poly> &out, int face, std::vector<glm::vec3> verts, const glm::vec3 &outDir)
    {
      glm::vec3 n = polyNormal(verts);
      if(glm::dot(n, outDir) < 0.0f) {
        // keep vertex 0 as the fan origin
        std::reverse(verts.begin() + 1, verts.end());
        n = -n;
      }
      out.push_back({face, n, std::move(verts)});
    }

    void genBox(std::vector<Poly> &out, glm::vec3 h)
    {
      addPoly(out, 0, {{ h.x,-h.y,-h.z},{ h.x, h.y,-h.z},{ h.x, h.y, h.z},{ h.x,-h.y, h.z}}, { 1, 0, 0});
      addPoly(out, 1, {{-h.x,-h.y,-h.z},{-h.x,-h.y, h.z},{-h.x, h.y, h.z},{-h.x, h.y,-h.z}}, {-1, 0, 0});
      addPoly(out, 2, {{-h.x, h.y,-h.z},{-h.x, h.y, h.z},{ h.x, h.y, h.z},{ h.x, h.y,-h.z}}, { 0, 1, 0});
      addPoly(out, 3, {{-h.x,-h.y,-h.z},{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z},{-h.x,-h.y, h.z}}, { 0,-1, 0});
      addPoly(out, 4, {{-h.x,-h.y, h.z},{ h.x,-h.y, h.z},{ h.x, h.y, h.z},{-h.x, h.y, h.z}}, { 0, 0, 1});
      addPoly(out, 5, {{-h.x,-h.y,-h.z},{-h.x, h.y,-h.z},{ h.x, h.y,-h.z},{ h.x,-h.y,-h.z}}, { 0, 0,-1});
    }

    // Ramp: full height at the back (-Z), down to zero at the front (+Z)
    void genWedge(std::vector<Poly> &out, glm::vec3 h)
    {
      glm::vec3 slopeDir = glm::normalize(glm::vec3{0.0f, 2.0f*h.z, 2.0f*h.y});
      addPoly(out, 0, {{-h.x, h.y,-h.z},{ h.x, h.y,-h.z},{ h.x,-h.y, h.z},{-h.x,-h.y, h.z}}, slopeDir);
      addPoly(out, 1, {{-h.x,-h.y,-h.z},{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z},{-h.x,-h.y, h.z}}, { 0,-1, 0});
      addPoly(out, 2, {{-h.x,-h.y,-h.z},{-h.x, h.y,-h.z},{ h.x, h.y,-h.z},{ h.x,-h.y,-h.z}}, { 0, 0,-1});
      addPoly(out, 3, {{-h.x,-h.y,-h.z},{-h.x,-h.y, h.z},{-h.x, h.y,-h.z}}, {-1, 0, 0});
      addPoly(out, 4, {{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z},{ h.x, h.y,-h.z}}, { 1, 0, 0});
    }

    // Upright (Y) cylinder, elliptic if X/Z differ, flat shaded sides
    void genCylinder(std::vector<Poly> &out, glm::vec3 h, int sides)
    {
      std::vector<glm::vec3> top{}, bottom{};
      // offset by half a segment so flat sides face the axes (a 4-sided cylinder is axis aligned)
      float angOffset = PI / (float)sides;
      for(int i=0; i<sides; ++i) {
        float a0 = angOffset + (float)i     / (float)sides * 2.0f * PI;
        float a1 = angOffset + (float)(i+1) / (float)sides * 2.0f * PI;
        glm::vec2 p0{std::cos(a0) * h.x, std::sin(a0) * h.z};
        glm::vec2 p1{std::cos(a1) * h.x, std::sin(a1) * h.z};
        glm::vec3 mid{(p0.x + p1.x) * 0.5f, 0.0f, (p0.y + p1.y) * 0.5f};
        addPoly(out, 0, {{p0.x,-h.y,p0.y},{p1.x,-h.y,p1.y},{p1.x,h.y,p1.y},{p0.x,h.y,p0.y}}, mid);
        top.push_back({p0.x, h.y, p0.y});
        bottom.push_back({p0.x, -h.y, p0.y});
      }
      addPoly(out, 1, top, {0, 1, 0});
      addPoly(out, 2, bottom, {0,-1, 0});
    }

    // Stairs rising towards the back (-Z), first step at the front (+Z)
    void genStairs(std::vector<Poly> &out, glm::vec3 h, int steps)
    {
      float depth = (2.0f * h.z) / (float)steps;
      float rise  = (2.0f * h.y) / (float)steps;

      // side profile in (z,y), starting at the back-bottom corner so a fan from it covers the
      // (star-shaped) staircase without T-junctions
      std::vector<glm::vec2> profile{};
      profile.push_back({-h.z, -h.y});
      profile.push_back({ h.z, -h.y});

      for(int i=0; i<steps; ++i) {
        float zFront = h.z - (float)i * depth;
        float zBack  = zFront - depth;
        float yTop   = -h.y + (float)(i+1) * rise;
        float yLow   = yTop - rise;

        addPoly(out, 0, {{-h.x,yTop,zBack},{-h.x,yTop,zFront},{h.x,yTop,zFront},{h.x,yTop,zBack}}, {0,1,0});
        addPoly(out, 1, {{-h.x,yLow,zFront},{h.x,yLow,zFront},{h.x,yTop,zFront},{-h.x,yTop,zFront}}, {0,0,1});

        profile.push_back({zFront, yTop});
        profile.push_back({zBack, yTop});
      }
      // the last point is the back-top corner, which closes the loop down to the start

      addPoly(out, 2, {{-h.x,-h.y,-h.z},{h.x,-h.y,-h.z},{h.x,-h.y,h.z},{-h.x,-h.y,h.z}}, {0,-1,0});
      addPoly(out, 3, {{-h.x,-h.y,-h.z},{-h.x,h.y,-h.z},{h.x,h.y,-h.z},{h.x,-h.y,-h.z}}, {0,0,-1});

      std::vector<glm::vec3> left{}, right{};
      for(auto &p : profile) {
        left.push_back({-h.x, p.y, p.x});
        right.push_back({ h.x, p.y, p.x});
      }
      addPoly(out, 4, left,  {-1,0,0});
      addPoly(out, 5, right, { 1,0,0});
    }

    // Picks the projection plane from the dominant normal axis (like Hammer's world alignment)
    glm::vec2 projectUV(const glm::vec3 &p, const glm::vec3 &n)
    {
      glm::vec3 a = glm::abs(n);
      if(a.y >= a.x && a.y >= a.z) {
        return {p.x, n.y >= 0.0f ? p.z : -p.z};
      }
      if(a.x >= a.z) {
        return {n.x >= 0.0f ? -p.z : p.z, -p.y};
      }
      return {n.z >= 0.0f ? p.x : -p.x, -p.y};
    }
  }

  const char* shapeName(int shape)
  {
    switch(shape) {
      case SHAPE_BOX: return "Box";
      case SHAPE_WEDGE: return "Wedge";
      case SHAPE_CYLINDER: return "Cylinder";
      case SHAPE_STAIRS: return "Stairs";
      default: return "?";
    }
  }

  int faceCount(int shape)
  {
    switch(shape) {
      case SHAPE_BOX: return std::size(FACES_BOX);
      case SHAPE_WEDGE: return std::size(FACES_WEDGE);
      case SHAPE_CYLINDER: return std::size(FACES_CYLINDER);
      case SHAPE_STAIRS: return std::size(FACES_STAIRS);
      default: return 0;
    }
  }

  const char* faceName(int shape, int face)
  {
    if(face < 0 || face >= faceCount(shape))return "?";
    switch(shape) {
      case SHAPE_BOX: return FACES_BOX[face];
      case SHAPE_WEDGE: return FACES_WEDGE[face];
      case SHAPE_CYLINDER: return FACES_CYLINDER[face];
      case SHAPE_STAIRS: return FACES_STAIRS[face];
      default: return "?";
    }
  }

  Params sanitize(const Params &p)
  {
    Params res = p;
    res.shape = std::clamp(p.shape, 0, SHAPE_COUNT-1);
    for(int i=0; i<3; ++i) {
      float v = std::abs(p.size[i]);
      res.size[i] = std::isfinite(v) ? std::max(v, 0.001f) : 1.0f;
    }
    res.sides = std::clamp(p.sides, SIDES_MIN, SIDES_MAX);
    res.steps = std::clamp(p.steps, STEPS_MIN, STEPS_MAX);
    return res;
  }

  std::vector<Poly> generatePolys(const Params &pIn)
  {
    Params p = sanitize(pIn);
    glm::vec3 h = p.size * 0.5f;
    std::vector<Poly> res{};
    switch(p.shape) {
      default:
      case SHAPE_BOX: genBox(res, h); break;
      case SHAPE_WEDGE: genWedge(res, h); break;
      case SHAPE_CYLINDER: genCylinder(res, h, p.sides); break;
      case SHAPE_STAIRS: genStairs(res, h, p.steps); break;
    }
    return res;
  }

  std::vector<Tri> triangulate(
    const std::vector<Poly> &polys,
    const std::vector<FaceSurface> &faces,
    const glm::mat4 &toOut,
    const glm::mat4 &toUV
  ) {
    std::vector<Tri> res{};
    glm::mat3 normOut = glm::transpose(glm::inverse(glm::mat3(toOut)));
    glm::mat3 normUV  = glm::transpose(glm::inverse(glm::mat3(toUV)));
    FaceSurface defFace{};

    for(auto &poly : polys)
    {
      if(poly.verts.size() < 3)continue;
      const FaceSurface &surf = (poly.face >= 0 && poly.face < (int)faces.size()) ? faces[poly.face] : defFace;

      glm::vec2 tile = surf.tileSize;
      if(std::abs(tile.x) < 0.0001f)tile.x = 0.0001f;
      if(std::abs(tile.y) < 0.0001f)tile.y = 0.0001f;

      glm::vec3 nUV = glm::normalize(normUV * poly.normal);
      glm::vec3 nOut = glm::normalize(normOut * poly.normal);

      std::vector<Vert> verts{};
      glm::vec2 uvMin{INFINITY};
      for(auto &p : poly.verts) {
        glm::vec3 pUV = glm::vec3(toUV * glm::vec4(p, 1.0f));
        glm::vec2 uv = projectUV(pUV, nUV) / tile + surf.offset;
        uvMin = glm::min(uvMin, uv);
        verts.push_back({glm::vec3(toOut * glm::vec4(p, 1.0f)), nOut, uv});
      }

      // whole repeats can be removed without changing the look, keeps N64 UVs in range
      glm::vec2 uvShift = glm::floor(uvMin);
      for(auto &v : verts)v.uv -= uvShift;

      for(size_t i=1; i+1<verts.size(); ++i) {
        res.push_back({{verts[0], verts[i], verts[i+1]}, poly.face});
      }
    }
    return res;
  }

  uint32_t triangleCount(const Params &pIn)
  {
    Params p = sanitize(pIn);
    switch(p.shape) {
      default:
      case SHAPE_BOX: return 12;
      case SHAPE_WEDGE: return 8;
      case SHAPE_CYLINDER: return p.sides * 2 + (p.sides - 2) * 2;
      case SHAPE_STAIRS: {
        // treads + risers + bottom + back + 2 side profiles (2*steps+2 verts each)
        uint32_t profileVerts = 2 * p.steps + 2;
        return p.steps * 4 + 2 + 2 + (profileVerts - 2) * 2;
      }
    }
  }
}
