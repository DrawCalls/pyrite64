/**
* @license MIT
*/
#include "glbWriter.h"
#include "glm/common.hpp"

#include <algorithm>
#include <cstring>

namespace Utils::Glb
{
  namespace
  {
    constexpr uint32_t GL_FLOAT = 5126;
    constexpr uint32_t GL_UNSIGNED_INT = 5125;
    constexpr uint32_t GL_ARRAY_BUFFER = 34962;
    constexpr uint32_t GL_ELEMENT_ARRAY_BUFFER = 34963;
    constexpr uint32_t GL_LINEAR = 9729;
    constexpr uint32_t GL_LINEAR_MIPMAP_LINEAR = 9987;
    constexpr uint32_t GL_REPEAT = 10497;

    struct BinBuilder
    {
      std::vector<uint8_t> data{};
      nlohmann::json views = nlohmann::json::array();
      nlohmann::json accessors = nlohmann::json::array();

      void align4() {
        while(data.size() % 4)data.push_back(0);
      }

      int addView(const void* src, size_t size, uint32_t target) {
        align4();
        size_t offset = data.size();
        data.resize(offset + size);
        if(size)memcpy(data.data() + offset, src, size);
        views.push_back({
          {"buffer", 0},
          {"byteOffset", offset},
          {"byteLength", size},
          {"target", target}
        });
        return (int)views.size() - 1;
      }

      template<typename T>
      int addFloatAccessor(const std::vector<T> &vals, const char* type, bool minMax = false) {
        int view = addView(vals.data(), vals.size() * sizeof(T), GL_ARRAY_BUFFER);
        nlohmann::json acc{
          {"bufferView", view},
          {"componentType", GL_FLOAT},
          {"count", vals.size()},
          {"type", type}
        };
        if(minMax && !vals.empty()) {
          T vMin = vals[0], vMax = vals[0];
          for(auto &v : vals) { vMin = glm::min(vMin, v); vMax = glm::max(vMax, v); }
          nlohmann::json jMin = nlohmann::json::array(), jMax = nlohmann::json::array();
          for(int i=0; i<T::length(); ++i) { jMin.push_back(vMin[i]); jMax.push_back(vMax[i]); }
          acc["min"] = jMin;
          acc["max"] = jMax;
        }
        accessors.push_back(acc);
        return (int)accessors.size() - 1;
      }

      int addIndexAccessor(const std::vector<uint32_t> &idx) {
        int view = addView(idx.data(), idx.size() * sizeof(uint32_t), GL_ELEMENT_ARRAY_BUFFER);
        accessors.push_back({
          {"bufferView", view},
          {"componentType", GL_UNSIGNED_INT},
          {"count", idx.size()},
          {"type", "SCALAR"}
        });
        return (int)accessors.size() - 1;
      }
    };

    void writeU32(std::vector<uint8_t> &out, uint32_t v) {
      for(int i=0; i<4; ++i)out.push_back((v >> (i*8)) & 0xFF);
    }

    nlohmann::json ccJson(int a, int b, int c, int d, int aA, int bA, int cA, int dA) {
      return {
        {"A", a}, {"B", b}, {"C", c}, {"D", d},
        {"A_alpha", aA}, {"B_alpha", bA}, {"C_alpha", cA}, {"D_alpha", dA}
      };
    }

    int log2Ceil(int x) {
      int res = 0;
      while((1 << res) < x)++res;
      return res;
    }
  }

  std::string encodeUri(const std::string &path)
  {
    std::string res{};
    constexpr const char* HEX = "0123456789ABCDEF";
    for(unsigned char c : path) {
      bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
      if(keep) {
        res += (char)c;
      } else {
        res += '%';
        res += HEX[c >> 4];
        res += HEX[c & 0xF];
      }
    }
    return res;
  }

  nlohmann::json fast64Material(const std::string &texRelPath, int texWidth, int texHeight)
  {
    // raw RDP combiner inputs, see fast64 / n64brew "Set Combine Mode"
    constexpr int A_TEX0 = 1, A_ZERO = 8;
    constexpr int B_ZERO = 8;
    constexpr int C_SHADE = 4, C_ZERO = 16;
    constexpr int D_SHADE = 4, D_ZERO = 7;
    constexpr int ALPHA_ZERO = 7, ALPHA_ONE = 6;

    bool textured = !texRelPath.empty();
    nlohmann::json cc = textured
      ? ccJson(A_TEX0, B_ZERO, C_SHADE, D_ZERO, ALPHA_ZERO, ALPHA_ZERO, ALPHA_ZERO, ALPHA_ONE)
      : ccJson(A_ZERO, B_ZERO, C_ZERO, D_SHADE, ALPHA_ZERO, ALPHA_ZERO, ALPHA_ZERO, ALPHA_ONE);

    nlohmann::json mat{
      {"combiner1", cc},
      {"combiner2", cc},
      // no "set_prim"/"set_env": the importer then also expects their colors
      {"draw_layer", {{"oot", 0}, {"sm64", 1}}},
      {"rdp_settings", {
        {"g_mdsft_cycletype", 0}, // 1-cycle
        {"g_cull_back", 1},
        {"g_cull_front", 0},
        {"g_fog", 0},
        {"g_mdsft_text_filt", 2}, // bilinear
        {"g_tex_gen", 0},
        {"set_rendermode", 0}
      }}
    };

    if(textured) {
      auto tile = [](int size) -> nlohmann::json {
        size = std::max(size, 1);
        return {
          {"low", 0.0f},
          {"high", (float)(size - 1)},
          {"mask", log2Ceil(size)},
          {"shift", 0},
          {"clamp", 0},
          {"mirror", 0}
        };
      };
      mat["tex0"] = {
        {"tex", {{"name", texRelPath}}},
        {"S", tile(texWidth)},
        {"T", tile(texHeight)}
      };
    }

    return {{"f3d_mat", mat}};
  }

  std::vector<uint8_t> write(const std::vector<Mesh> &meshes, const std::vector<Material> &materials)
  {
    BinBuilder bin{};
    nlohmann::json doc{
      {"asset", {{"version", "2.0"}, {"generator", "Pyrite64 Brush Bake"}}},
      {"scene", 0}
    };

    nlohmann::json jsonMats = nlohmann::json::array();
    nlohmann::json images = nlohmann::json::array();
    nlohmann::json textures = nlohmann::json::array();

    for(auto &mat : materials)
    {
      nlohmann::json pbr{
        {"baseColorFactor", {mat.baseColor.r, mat.baseColor.g, mat.baseColor.b, mat.baseColor.a}},
        {"metallicFactor", 0.0f},
        {"roughnessFactor", 1.0f}
      };

      if(!mat.texUri.empty()) {
        images.push_back({{"uri", encodeUri(mat.texUri)}});
        textures.push_back({{"source", images.size() - 1}, {"sampler", 0}});
        pbr["baseColorTexture"] = {{"index", textures.size() - 1}};
      }

      nlohmann::json jm{{"name", mat.name}, {"pbrMetallicRoughness", pbr}};
      if(!mat.extras.is_null())jm["extras"] = mat.extras;
      jsonMats.push_back(jm);
    }

    nlohmann::json jsonMeshes = nlohmann::json::array();
    nlohmann::json nodes = nlohmann::json::array();
    nlohmann::json sceneNodes = nlohmann::json::array();

    for(auto &mesh : meshes)
    {
      nlohmann::json prims = nlohmann::json::array();
      for(auto &prim : mesh.prims)
      {
        if(prim.indices.empty() || prim.pos.empty())continue;

        nlohmann::json attr{};
        attr["POSITION"] = bin.addFloatAccessor(prim.pos, "VEC3", true);
        if(prim.norm.size() == prim.pos.size())attr["NORMAL"] = bin.addFloatAccessor(prim.norm, "VEC3");
        if(prim.color.size() == prim.pos.size())attr["COLOR_0"] = bin.addFloatAccessor(prim.color, "VEC4");
        if(prim.uv.size() == prim.pos.size())attr["TEXCOORD_0"] = bin.addFloatAccessor(prim.uv, "VEC2");

        nlohmann::json jp{
          {"attributes", attr},
          {"indices", bin.addIndexAccessor(prim.indices)},
          {"mode", 4}
        };
        if(prim.material >= 0)jp["material"] = prim.material;
        prims.push_back(jp);
      }
      if(prims.empty())continue;

      jsonMeshes.push_back({{"name", mesh.name}, {"primitives", prims}});
      nlohmann::json node{{"name", mesh.name}, {"mesh", jsonMeshes.size() - 1}};
      if(mesh.translation != glm::vec3{0.0f}) {
        node["translation"] = {mesh.translation.x, mesh.translation.y, mesh.translation.z};
      }
      nodes.push_back(node);
      sceneNodes.push_back(nodes.size() - 1);
    }

    bin.align4();

    doc["scenes"] = nlohmann::json::array({{{"nodes", sceneNodes}}});
    doc["nodes"] = nodes;
    doc["meshes"] = jsonMeshes;
    if(!jsonMats.empty())doc["materials"] = jsonMats;
    if(!images.empty()) {
      doc["images"] = images;
      doc["textures"] = textures;
      doc["samplers"] = nlohmann::json::array({{
        {"magFilter", GL_LINEAR}, {"minFilter", GL_LINEAR_MIPMAP_LINEAR},
        {"wrapS", GL_REPEAT}, {"wrapT", GL_REPEAT}
      }});
    }
    if(!bin.views.empty()) {
      doc["buffers"] = nlohmann::json::array({{{"byteLength", bin.data.size()}}});
      doc["bufferViews"] = bin.views;
      doc["accessors"] = bin.accessors;
    }

    std::string jsonStr = doc.dump();
    while(jsonStr.size() % 4)jsonStr += ' ';

    std::vector<uint8_t> out{};
    uint32_t totalSize = 12 + 8 + jsonStr.size() + (bin.data.empty() ? 0 : 8 + bin.data.size());
    writeU32(out, 0x46546C67); // "glTF"
    writeU32(out, 2);
    writeU32(out, totalSize);

    writeU32(out, jsonStr.size());
    writeU32(out, 0x4E4F534A); // "JSON"
    out.insert(out.end(), jsonStr.begin(), jsonStr.end());

    if(!bin.data.empty()) {
      writeU32(out, bin.data.size());
      writeU32(out, 0x004E4942); // "BIN\0"
      out.insert(out.end(), bin.data.begin(), bin.data.end());
    }
    return out;
  }
}
