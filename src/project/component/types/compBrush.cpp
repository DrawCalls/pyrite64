/**
* @license MIT
*/
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../editor/brushTools.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../../utils/hash.h"
#include "../../assetManager.h"
#include "../../../editor/pages/parts/viewport3D.h"
#include "../../../renderer/scene.h"
#include "../../../utils/meshGen.h"
#include "../../../utils/colors.h"
#include "../../../shader/defines.h"
#include "../shared/materialInstance.h"

#include <algorithm>
#include <cmath>
#include "glm/gtc/type_ptr.hpp"
#include "glm/gtc/matrix_transform.hpp"

namespace Project::Component::Brush
{
  namespace Geo = Utils::BrushGeo;

  namespace
  {
    // raw RDP 1-cycle combiner, same encoding as the tiny3d glTF importer
    constexpr uint64_t ccOneCycle(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                                  uint64_t aA, uint64_t bA, uint64_t cA, uint64_t dA) {
      return (a<<52) | (b<<28) | (c<<47) | (d<<15) | (a<<37) | (b<<24) | (c<<32) | (d<<6) |
             (aA<<44) | (bA<<12) | (cA<<41) | (dA<<9) | (aA<<21) | (bA<<3) | (cA<<18) | (dA<<0);
    }
    // must match Utils::Glb::fast64Material
    constexpr uint64_t CC_SHADE     = ccOneCycle(8, 8, 16, 4, 7, 7, 7, 6);
    constexpr uint64_t CC_TEX_SHADE = ccOneCycle(1, 8, 4, 7, 7, 7, 7, 6);
    constexpr int32_t FILTER_BILINEAR = 2;

    const std::vector<uint32_t> ALL_PARTS{};

    glm::ivec2 getTexSize(uint64_t texUUID) {
      if(!texUUID || !ctx.project)return {0,0};
      auto tex = ctx.project->getAssets().getEntryByUUID(texUUID);
      if(!tex || !tex->texture)return {0,0};
      return {tex->texture->getWidth(), tex->texture->getHeight()};
    }

    uint16_t packNormal(glm::vec3 n) {
      auto p = glm::clamp(glm::round(n * glm::vec3{15.5f, 31.5f, 15.5f}),
        glm::vec3{-16.0f, -32.0f, -16.0f}, glm::vec3{15.0f, 31.0f, 15.0f});
      return (((int16_t)p.x & 0b11111) << 11) | (((int16_t)p.y & 0b111111) << 5) | ((int16_t)p.z & 0b11111);
    }

    int16_t toS16(float v) {
      return (int16_t)std::clamp(std::round(v), -32768.0f, 32767.0f);
    }
  }

  struct Data
  {
    PROP_S32(shape);
    PROP_VEC3(size);
    PROP_S32(sides);
    PROP_S32(steps);
    std::vector<Geo::FaceSurface> faces{};

    // editor state
    int selFace{-1}; // -1 = all faces

    Assets::Model3D model{};
    std::shared_ptr<Renderer::N64Mesh> mesh{};
    Shared::MaterialInstance matInstance{};
    Renderer::Object obj3D{};
    uint64_t geoHash{0};
  };

  Geo::Params getParams(Object &obj, Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    return Geo::sanitize({
      .shape = data.shape.resolve(obj),
      .size = data.size.resolve(obj),
      .sides = data.sides.resolve(obj),
      .steps = data.steps.resolve(obj),
    });
  }

  const std::vector<Geo::FaceSurface>& getFaces(Entry &entry) {
    return static_cast<Data*>(entry.data.get())->faces;
  }

  glm::vec3& getSize(Object &obj, Entry &entry) {
    return static_cast<Data*>(entry.data.get())->size.resolve(obj);
  }

  void setShape(Entry &entry, int shape)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    data.shape.value = std::clamp(shape, 0, Geo::SHAPE_COUNT-1);
    data.faces.resize(Geo::faceCount(data.shape.value), data.faces.empty() ? Geo::FaceSurface{} : data.faces[0]);
    data.geoHash = 0;
  }

  std::shared_ptr<void> init(Object &obj)
  {
    auto data = std::make_shared<Data>();
    data->shape.value = Geo::SHAPE_BOX;
    data->size.value = {2.0f, 2.0f, 2.0f};
    data->sides.value = 8;
    data->steps.value = 4;
    Geo::FaceSurface face{};
    face.color = {0.72f, 0.72f, 0.72f, 1.0f};
    data->faces.resize(Geo::faceCount(Geo::SHAPE_BOX), face);
    return data;
  }

  nlohmann::json serialize(const Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    nlohmann::json faces = nlohmann::json::array();
    for(auto &f : data.faces) {
      faces.push_back({
        {"color", {f.color.r, f.color.g, f.color.b, f.color.a}},
        {"tex", f.texUUID},
        {"tile", {f.tileSize.x, f.tileSize.y}},
        {"offset", {f.offset.x, f.offset.y}},
      });
    }
    return Utils::JSON::Builder{}
      .set(data.shape)
      .set(data.size)
      .set(data.sides)
      .set(data.steps)
      .set("faces", faces)
      .doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc)
  {
    auto data = std::make_shared<Data>();
    Utils::JSON::readProp(doc, data->shape);
    Utils::JSON::readProp(doc, data->size, glm::vec3{2.0f});
    Utils::JSON::readProp(doc, data->sides, 8);
    Utils::JSON::readProp(doc, data->steps, 4);

    auto readVec = [](const nlohmann::json &j, auto &out) {
      if(!j.is_array())return;
      for(int i=0; i<(int)out.length() && i<(int)j.size(); ++i)out[i] = j[i].get<float>();
    };

    if(doc.contains("faces") && doc["faces"].is_array()) {
      for(auto &jf : doc["faces"]) {
        Geo::FaceSurface f{};
        if(jf.contains("color"))readVec(jf["color"], f.color);
        f.texUUID = jf.value("tex", (uint64_t)0);
        if(jf.contains("tile"))readVec(jf["tile"], f.tileSize);
        if(jf.contains("offset"))readVec(jf["offset"], f.offset);
        data->faces.push_back(f);
      }
    }
    int faceCount = Geo::faceCount(std::clamp(data->shape.value, 0, Geo::SHAPE_COUNT-1));
    data->faces.resize(faceCount, data->faces.empty() ? Geo::FaceSurface{} : data->faces[0]);
    return data;
  }

  void build(Object&, Entry &, Build::SceneCtx &)
  {
    // Editor-only, never written into the scene (see "Bake Brushes")
  }

  void draw(Object &obj, Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());

    if (ImTable::start("Comp", &obj)) {
      ImTable::add("Name", entry.name);

      std::vector<const char*> shapeNames{};
      for(int i=0; i<Geo::SHAPE_COUNT; ++i)shapeNames.push_back(Geo::shapeName(i));
      int shape = data.shape.value;
      if(ImTable::addComboBox("Shape", shape, shapeNames)) {
        setShape(entry, shape);
        data.selFace = -1;
      }

      ImTable::addObjProp("Size", data.size);
      if(data.shape.value == Geo::SHAPE_CYLINDER)ImTable::addObjProp("Sides", data.sides);
      if(data.shape.value == Geo::SHAPE_STAIRS)ImTable::addObjProp("Steps", data.steps);

      ImTable::add("Triangles");
      ImGui::Text("%u", Geo::triangleCount(getParams(obj, entry)));

      ImTable::add("");
      if(ImGui::Button(ICON_MDI_GRID " Snap to Grid")) {
        Editor::UndoRedo::getHistory().markChanged("Snap Brush");
        auto &size = data.size.resolve(obj);
        size = glm::max(Editor::BrushTools::snap(size), glm::vec3{Editor::BrushTools::getGridSize()});
        // snap the min corner, so faces land on grid lines
        auto &pos = obj.pos.resolve(obj);
        pos = Editor::BrushTools::snap(pos - size * 0.5f) + size * 0.5f;
      }
      ImGui::SameLine();
      if(ImGui::Button(ICON_MDI_EXPORT " Bake...")) {
        Editor::BrushTools::openBakePopup();
      }
      ImTable::end();
    }

    if(ImGui::CollapsingSubHeader("Faces", ImGuiTreeNodeFlags_DefaultOpen) && ImTable::start("Faces", &obj))
    {
      int faceCount = (int)data.faces.size();
      if(data.selFace >= faceCount)data.selFace = -1;

      ImTable::add("Face");
      const char* preview = data.selFace < 0 ? "All Faces" : Geo::faceName(data.shape.value, data.selFace);
      if(ImGui::BeginCombo("##face", preview)) {
        if(ImGui::Selectable("All Faces", data.selFace < 0))data.selFace = -1;
        for(int i=0; i<faceCount; ++i) {
          ImGui::PushID(i);
          if(ImGui::Selectable(Geo::faceName(data.shape.value, i), data.selFace == i))data.selFace = i;
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }

      if(faceCount > 0)
      {
        // edits the selected face, or all of them at once (only the changed field)
        const Geo::FaceSurface orgFace = data.faces[std::max(data.selFace, 0)];
        Geo::FaceSurface face = orgFace;

        ImTable::add("Color", face.color);

        auto &texList = ctx.project->getAssets().getTypeEntries(FileType::IMAGE);
        ImTable::addAssetVecComboBox("Texture", texList, face.texUUID);
        if(face.texUUID) {
          ImGui::SameLine();
          if(ImGui::SmallButton(ICON_MDI_CLOSE)) {
            face.texUUID = 0;
            Editor::UndoRedo::getHistory().markChanged("Clear Texture");
          }
          ImGui::SetItemTooltip("Remove texture");
        }

        ImTable::add("Tile Size (m)", face.tileSize);
        ImTable::add("Offset", face.offset);

        auto applyFace = [&](Geo::FaceSurface &f) {
          if(face.color != orgFace.color)f.color = face.color;
          if(face.texUUID != orgFace.texUUID)f.texUUID = face.texUUID;
          if(face.tileSize != orgFace.tileSize)f.tileSize = face.tileSize;
          if(face.offset != orgFace.offset)f.offset = face.offset;
        };
        if(data.selFace < 0) {
          for(auto &f : data.faces)applyFace(f);
        } else {
          applyFace(data.faces[data.selFace]);
        }

        auto texSize = getTexSize(face.texUUID);
        if(face.texUUID && texSize.x > 0) {
          bool pow2 = (texSize.x & (texSize.x-1)) == 0 && (texSize.y & (texSize.y-1)) == 0;
          if(!pow2) {
            ImTable::add("");
            ImGui::TextColored({1.0f, 0.5f, 0.5f, 1.0f}, "Texture size is not a power of 2, it can't repeat on N64");
          }
        }
      }
      ImTable::end();
    }
  }

  void draw3D(Object& obj, Entry &entry, Editor::Viewport3D &vp, SDL_GPUCommandBuffer* cmdBuff, SDL_GPURenderPass* pass)
  {
    if(!vp.isFirst3DLayerPass())return; // brushes have no draw-layer, draw them once
    Data &data = *static_cast<Data*>(entry.data.get());
    auto params = getParams(obj, entry);
    auto trans = obj.getDisplayTrans();

    auto &sceneConf = ctx.project->getScenes().getLoadedScene()->conf;
    bool noLight = sceneConf.renderPipeline.value == 2;

    // world-aligned UVs follow the brush position/rotation (scale is folded into the size on release)
    glm::mat4 uvMat = glm::translate(glm::mat4{1.0f}, trans.pos) * glm::mat4_cast(trans.rot);

    // rebuild only if anything affecting the mesh changed
    uint64_t hash = Utils::Hash::crc64(std::string_view{(const char*)&params, sizeof(params)});
    hash ^= Utils::Hash::crc64(std::string_view{(const char*)glm::value_ptr(uvMat), sizeof(uvMat)}) * 3;
    for(auto &f : data.faces) {
      hash = hash * 31 + Utils::Hash::crc64(std::string_view{(const char*)&f, sizeof(f)});
      auto ts = getTexSize(f.texUUID);
      hash = hash * 31 + (uint64_t)ts.x * 4099 + (uint64_t)ts.y;
    }
    hash = hash * 31 + (noLight ? 1 : 2);

    if(!data.mesh || hash != data.geoHash)
    {
      data.geoHash = hash;
      auto tris = Geo::triangulate(Geo::generatePolys(params), data.faces, glm::mat4{1.0f}, uvMat);

      float maxExt = std::max({params.size.x, params.size.y, params.size.z}) * 0.5f;
      data.model = {};
      data.model.autoBaseScale = std::min(64.0f, 32000.0f / std::max(maxExt, 0.001f));

      // one part (= draw call) per texture, face colors go into vertex colors
      std::vector<uint64_t> partTex{};
      for(auto &tri : tris)
      {
        auto &face = data.faces[std::clamp(tri.face, 0, (int)data.faces.size()-1)];
        auto it = std::find(partTex.begin(), partTex.end(), face.texUUID);
        size_t partIdx = it - partTex.begin();
        if(it == partTex.end()) {
          partTex.push_back(face.texUUID);
          auto &part = data.model.t3dm.models.emplace_back();
          part.name = "brush" + std::to_string(partIdx);
          part.materialName = "brush_mat" + std::to_string(face.texUUID);

          auto texSize = getTexSize(face.texUUID);
          Assets::Material mat{};
          mat.ccSet.value = true;
          mat.drawFlags.value = T3D_FLAG_DEPTH | T3D_FLAG_SHADED | T3D_FLAG_CULL_BACK;
          if(noLight)mat.drawFlags.value |= T3D_FLAG_NO_LIGHT;
          mat.filterSet.value = true;
          mat.filter.value = FILTER_BILINEAR;
          mat.cc.value = CC_SHADE;
          if(face.texUUID && texSize.x > 0) {
            mat.cc.value = CC_TEX_SHADE;
            mat.drawFlags.value |= T3D_FLAG_TEXTURED;
            mat.tex0.set.value = true;
            mat.tex0.texUUID.value = face.texUUID;
            mat.tex0.texSize.value = texSize;
            mat.tex0.repeat.value = {2048.0f, 2048.0f};
          }
          data.model.materials[part.materialName] = mat;
        }

        auto texSize = getTexSize(face.texUUID);
        // unlit preview gets a fake light so the shape stays readable
        T3DM::TriangleT3D t3dTri{};
        for(int i=0; i<3; ++i) {
          auto &v = tri.v[i];
          auto &out = t3dTri.vert[i];
          glm::vec3 p = v.pos * data.model.autoBaseScale;
          out.pos[0] = toS16(p.x); out.pos[1] = toS16(p.y); out.pos[2] = toS16(p.z);
          out.norm = packNormal(v.norm);

          glm::vec4 col = glm::clamp(face.color, 0.0f, 1.0f);
          if(noLight) {
            glm::vec3 nWorld = trans.rot * v.norm;
            float shade = 0.7f + 0.3f * glm::dot(nWorld, glm::normalize(glm::vec3{0.35f, 1.0f, 0.6f}));
            col = glm::vec4{glm::vec3(col) * shade, col.a};
          }
          glm::u8vec4 c8 = glm::u8vec4(glm::round(col * 255.0f));
          out.rgba = ((uint32_t)c8.r << 24) | ((uint32_t)c8.g << 16) | ((uint32_t)c8.b << 8) | c8.a;
          out.s = toS16(v.uv.x * texSize.x * 32.0f);
          out.t = toS16(v.uv.y * texSize.y * 32.0f);
          out.boneIndex = -1;
        }
        data.model.t3dm.models[partIdx].triangles.push_back(t3dTri);
      }

      if(!data.mesh)data.mesh = std::make_shared<Renderer::N64Mesh>();
      data.mesh->fromT3DM(data.model, ctx.project->getAssets());
      data.mesh->recreate(*ctx.scene);
      data.obj3D.setMesh(data.mesh);
    }

    data.obj3D.setObjectID(obj.uuid);
    data.obj3D.uniform.modelMat = makeModelMatrix(obj, 1.0f / data.model.autoBaseScale);
    data.obj3D.uniform.mat.flags = 0;
    data.obj3D.uniform.mat.blender = {0, 0};
    applyLayerFog(data.obj3D.uniform.mat, sceneConf, 0, obj, vp.isFogPreviewed());

    data.obj3D.draw(pass, cmdBuff, {
      .partsIndices = ALL_PARTS,
      .model = &data.model,
      .matInstance = &data.matInstance,
      .obj = obj,
    });

    if(ctx.isObjectSelected(obj.uuid))
    {
      auto modelMat = glm::recompose(trans.scale, trans.rot, trans.pos, glm::vec3{0.0f}, glm::vec4{0,0,0,1});
      glm::u8vec4 col = Utils::Colors::kSelectionTint;
      auto &lines = *vp.getLines();
      Utils::Mesh::addLineBox(lines, trans.pos, params.size * 0.5f * trans.scale + 0.002f, col, trans.rot);

      // outline the face being edited in the inspector
      if(data.selFace >= 0)
      {
        glm::u8vec4 faceCol{0x40, 0xE0, 0xFF, 0xFF};
        for(auto &poly : Geo::generatePolys(params)) {
          if(poly.face != data.selFace)continue;
          glm::vec3 offset = poly.normal * 0.004f;
          for(size_t i=0; i<poly.verts.size(); ++i) {
            auto a = glm::vec3(modelMat * glm::vec4(poly.verts[i] + offset, 1.0f));
            auto b = glm::vec3(modelMat * glm::vec4(poly.verts[(i+1) % poly.verts.size()] + offset, 1.0f));
            Utils::Mesh::addLine(lines, a, b, faceCol);
          }
        }
      }
    }
  }

  Utils::AABB getAABB(Object &obj, Entry &entry)
  {
    auto params = getParams(obj, entry);
    Utils::AABB aabb{};
    aabb.addPoint(-params.size * 0.5f);
    aabb.addPoint(params.size * 0.5f);
    return aabb;
  }
}
