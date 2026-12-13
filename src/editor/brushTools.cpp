/**
* @license MIT
*/
#include "brushTools.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <tuple>

#include "imgui.h"
#include "IconsMaterialDesignIcons.h"
#include "glm/gtc/matrix_transform.hpp"
#include "../context.h"
#include "../project/project.h"
#include "../project/assetManager.h"
#include "../project/scene/scene.h"
#include "../project/scene/object.h"
#include "../project/component/components.h"
#include "../utils/brushGeo.h"
#include "../utils/glbWriter.h"
#include "../utils/logger.h"
#include "imgui/notification.h"
#include "undoRedo.h"

namespace fs = std::filesystem;
namespace Geo = Utils::BrushGeo;

namespace Editor::BrushTools
{
  namespace
  {
    float gridSize{0.25f};
    bool bakePopupRequested{false};
    BakeSettings bakeSettings{};
    char bakeNameBuf[128]{"blockout"};
    bool bakeNameEdited{false};

    struct BrushRef
    {
      Project::Object *obj{};
      Project::Component::Entry *comp{};
    };

    void collectBrushes(Project::Object &obj, bool selectedOnly, bool includeDisabled, std::vector<BrushRef> &out)
    {
      if(!obj.enabled)return;
      if(obj.parent && !obj.isPrefabInstance()) {
        if(auto comp = getBrushComp(obj)) {
          bool enabled = comp->enabled.resolve(obj);
          if((enabled || includeDisabled) && (!selectedOnly || ctx.isObjectSelected(obj.uuid))) {
            out.push_back({&obj, comp});
          }
        }
      }
      for(auto &child : obj.children)collectBrushes(*child, selectedOnly, includeDisabled, out);
    }

    std::string sanitizeName(const std::string &name)
    {
      std::string res{};
      for(char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
          || c == '-' || c == '_' || c == '/';
        res += ok ? c : '_';
      }
      // no absolute paths or empty path segments
      while(!res.empty() && res.front() == '/')res.erase(res.begin());
      while(!res.empty() && res.back() == '/')res.pop_back();
      return res;
    }

    glm::vec3 srgbToLinear(glm::vec3 c) {
      return glm::pow(glm::clamp(c, 0.0f, 1.0f), glm::vec3{2.2f});
    }

    // objects marked as bake output (optionally only the one for 'name')
    void collectOutputs(Project::Object &obj, std::vector<std::pair<Project::Object*, Project::Component::Entry*>> &out)
    {
      for(auto &comp : obj.components) {
        if(comp.id == COMP_ID_BRUSH_BAKE) {
          out.push_back({&obj, &comp});
          break;
        }
      }
      for(auto &child : obj.children)collectOutputs(*child, out);
    }

    Project::Object* findOutputObject(Project::Object &root, const std::string &name, uint64_t modelUUID)
    {
      std::vector<std::pair<Project::Object*, Project::Component::Entry*>> outputs{};
      collectOutputs(root, outputs);
      for(auto &[obj, comp] : outputs) {
        if(sanitizeName(Project::Component::BrushBake::getBakeName(*comp)) == name)return obj;
      }
      // older bakes without a marker: an object using the model
      std::function<Project::Object*(Project::Object&)> findModel = [&](Project::Object &obj) -> Project::Object* {
        for(auto &comp : obj.components) {
          if(comp.id == COMP_ID_MODEL && Project::Component::TABLE[comp.id].funcGetModelUUID(comp) == modelUUID) {
            return &obj;
          }
        }
        for(auto &child : obj.children) {
          if(auto res = findModel(*child))return res;
        }
        return nullptr;
      };
      return findModel(root);
    }

    glm::vec3 defaultSize(int shape) {
      switch(shape) {
        case Geo::SHAPE_WEDGE: return {2.0f, 1.0f, 2.0f};
        case Geo::SHAPE_STAIRS: return {2.0f, 1.0f, 2.0f};
        default: return {2.0f, 2.0f, 2.0f};
      }
    }
  }

  float getGridSize() { return gridSize; }
  void setGridSize(float size) { gridSize = std::clamp(size, 0.001f, 100.0f); }

  float snap(float v) { return std::round(v / gridSize) * gridSize; }
  glm::vec3 snap(const glm::vec3 &v) { return glm::round(v / gridSize) * gridSize; }

  Project::Component::Entry* getBrushComp(Project::Object &obj)
  {
    for(auto &comp : obj.components) {
      if(comp.id == COMP_ID_BRUSH)return &comp;
    }
    return nullptr;
  }

  std::shared_ptr<Project::Object> createBrush(Project::Scene &scene, int shape, const glm::vec3 &pos)
  {
    auto obj = scene.addObject(scene.getRootObject());
    if(!obj)return nullptr;

    obj->name = std::string{"Brush "} + Geo::shapeName(shape);
    obj->addComponent(COMP_ID_BRUSH);
    auto comp = getBrushComp(*obj);
    if(!comp)return obj;

    Project::Component::Brush::setShape(*comp, shape);
    auto &size = Project::Component::Brush::getSize(*obj, *comp);
    size = glm::max(snap(defaultSize(shape)), glm::vec3{gridSize});

    // put the bottom on the grid, centered around the target
    glm::vec3 minCorner = snap(pos - size * 0.5f);
    obj->pos.value = minCorner + size * 0.5f;

    ctx.setObjectSelection(obj->uuid);
    UndoRedo::getHistory().markChanged("Add Brush");
    return obj;
  }

  bool foldScale(Project::Object &obj)
  {
    auto comp = getBrushComp(obj);
    if(!comp)return false;

    auto &scale = obj.scale.resolve(obj);
    if(glm::all(glm::lessThan(glm::abs(scale - 1.0f), glm::vec3{0.0001f})))return false;

    auto &size = Project::Component::Brush::getSize(obj, *comp);
    size *= glm::abs(scale);
    scale = {1.0f, 1.0f, 1.0f};
    return true;
  }

  std::string defaultBakeName(Project::Scene &scene)
  {
    auto name = sanitizeName(scene.getName());
    std::replace(name.begin(), name.end(), '/', '_');
    return "blockout/" + (name.empty() ? std::string{"scene"} : name);
  }

  bool isHiddenInEditor(Project::Object &obj)
  {
    for(auto &comp : obj.components) {
      if(comp.id == COMP_ID_BRUSH_BAKE) {
        return comp.enabled.value && !Project::Component::BrushBake::isShownInEditor(comp);
      }
    }
    return false;
  }

  BakeResult bake(Project::Scene &scene, const BakeSettings &settings, std::function<void()> onDone)
  {
    BakeResult res{};
    if(!ctx.project) {
      res.message = "No project loaded";
      return res;
    }

    std::string name = sanitizeName(settings.name);
    if(name.empty()) {
      res.message = "Please enter a file name";
      return res;
    }

    std::vector<BrushRef> brushes{};
    collectBrushes(scene.getRootObject(), settings.selectedOnly, false, brushes);
    if(brushes.empty()) {
      res.message = settings.selectedOnly ? "No brushes selected" : "Scene has no (enabled) brushes";
      return res;
    }

    auto &assets = ctx.project->getAssets();
    fs::path assetDir = fs::path{ctx.project->getPath()} / "assets";
    fs::path filePath = assetDir / (name + ".glb");
    fs::path fileDir = filePath.parent_path();

    // triangles of all brushes in world space
    struct BakedTri { Geo::Tri tri; const Geo::FaceSurface *face; };
    std::vector<BakedTri> tris{};
    std::vector<std::vector<Geo::FaceSurface>> faceStore{};
    faceStore.reserve(brushes.size());
    glm::vec3 bbMin{INFINITY}, bbMax{-INFINITY};

    for(auto &b : brushes)
    {
      auto params = Project::Component::Brush::getParams(*b.obj, *b.comp);
      faceStore.push_back(Project::Component::Brush::getFaces(*b.comp));
      auto &faces = faceStore.back();
      auto trans = b.obj->getAuthoredTrans();

      glm::mat4 uvMat = glm::translate(glm::mat4{1.0f}, trans.pos) * glm::mat4_cast(trans.rot);
      glm::mat4 worldMat = uvMat * glm::scale(glm::mat4{1.0f}, trans.scale);

      for(auto &tri : Geo::triangulate(Geo::generatePolys(params), faces, worldMat, uvMat)) {
        for(auto &v : tri.v) {
          bbMin = glm::min(bbMin, v.pos);
          bbMax = glm::max(bbMax, v.pos);
        }
        int faceIdx = std::clamp(tri.face, 0, (int)faces.size()-1);
        tris.push_back({tri, &faces[faceIdx]});
      }
    }

    // world space: the model lines up with the brushes and with the level in Blender,
    // and re-bakes never need to move the placed object
    glm::vec3 origin{0.0f};

    // one material per texture + color (shows up nicely in Blender, colors also go into vertex colors)
    using MatKey = std::tuple<uint64_t, uint8_t, uint8_t, uint8_t, uint8_t>;
    std::map<MatKey, int> matIndex{};
    std::vector<Utils::Glb::Material> materials{};
    Utils::Glb::Mesh mesh{.name = fs::path{name}.filename().string()};
    bool uvOverflow = false;
    bool nonPow2 = false;

    for(auto &bt : tris)
    {
      auto &face = *bt.face;
      glm::u8vec4 c8 = glm::u8vec4(glm::round(glm::clamp(face.color, 0.0f, 1.0f) * 255.0f));

      auto texEntry = face.texUUID ? assets.getEntryByUUID(face.texUUID) : nullptr;
      uint64_t texKey = (texEntry && texEntry->texture) ? face.texUUID : 0;
      MatKey key{texKey, c8.r, c8.g, c8.b, c8.a};

      auto it = matIndex.find(key);
      if(it == matIndex.end())
      {
        Utils::Glb::Material mat{};
        char colHex[16];
        snprintf(colHex, sizeof(colHex), "%02X%02X%02X", c8.r, c8.g, c8.b);
        mat.baseColor = glm::vec4{srgbToLinear(glm::vec3(face.color)), face.color.a};

        std::string relTex{};
        int texW = 0, texH = 0;
        if(texKey) {
          relTex = fs::relative(fs::path{texEntry->path}, fileDir).generic_string();
          texW = texEntry->texture->getWidth();
          texH = texEntry->texture->getHeight();
          if((texW & (texW-1)) || (texH & (texH-1)))nonPow2 = true;
          mat.texUri = relTex;
          mat.name = "brush_" + fs::path{texEntry->path}.stem().string() + "_" + colHex;
        } else {
          mat.name = std::string{"brush_"} + colHex;
        }
        mat.extras = Utils::Glb::fast64Material(relTex, texW, texH);

        it = matIndex.emplace(key, (int)materials.size()).first;
        materials.push_back(mat);
        mesh.prims.push_back({.material = it->second});
      }

      auto &prim = mesh.prims[it->second];
      glm::vec4 colLinear{srgbToLinear(glm::vec3(face.color)), face.color.a};
      for(auto &v : bt.tri.v) {
        prim.indices.push_back(prim.pos.size());
        prim.pos.push_back(v.pos - origin);
        prim.norm.push_back(v.norm);
        prim.color.push_back(colLinear);
        prim.uv.push_back(v.uv);

        // N64 UVs are S10.5 texels, keep an eye on huge faces with small tiling
        if(texKey) {
          float maxTexel = std::max(std::abs(v.uv.x) * texEntry->texture->getWidth(),
                                    std::abs(v.uv.y) * texEntry->texture->getHeight());
          if(maxTexel > 1023.0f)uvOverflow = true;
        }
      }
    }

    auto glb = Utils::Glb::write({mesh}, materials);

    std::error_code ec{};
    fs::create_directories(fileDir, ec);
    {
      std::ofstream file{filePath, std::ios::binary | std::ios::trunc};
      if(!file) {
        res.message = "Could not write file: " + filePath.string();
        return res;
      }
      file.write((const char*)glb.data(), (std::streamsize)glb.size());
    }

    res.success = true;
    res.path = filePath.string();
    res.brushCount = brushes.size();
    res.triCount = tris.size();
    res.message = "Baked " + std::to_string(res.brushCount) + " brush(es), "
      + std::to_string(res.triCount) + " triangles -> assets/" + name + ".glb";

    if(uvOverflow) {
      Utils::Logger::log("Brush bake: some faces exceed the N64 UV range (1024 texels), "
        "increase the tile size or split large brushes", Utils::Logger::LEVEL_WARN);
    }
    if(nonPow2) {
      Utils::Logger::log("Brush bake: a texture is not a power of 2 in size and can't repeat on N64",
        Utils::Logger::LEVEL_WARN);
    }
    Utils::Logger::log(res.message);

    // asset reload frees GPU resources, so do it (and the placement) between frames
    auto *scenePtr = &scene;
    std::string pathStr = res.path;
    bool placeObject = settings.placeObject;
    bool addCollision = settings.addCollision;
    bool autoBake = !settings.selectedOnly;
    std::string objName = "Blockout (" + mesh.name + ")";
    ctx.deferAction([scenePtr, pathStr, placeObject, addCollision, autoBake, objName, name, onDone]()
    {
      auto &assets = ctx.project->getAssets();
      assets.reload();
      auto entry = assets.getByPath(pathStr);
      if(!entry) {
        Noti::add(Noti::Type::ERROR, "Baked model was not picked up by the asset manager");
      } else if(placeObject) {
        uint64_t uuid = entry->getUUID();
        if(!findOutputObject(scenePtr->getRootObject(), name, uuid))
        {
          auto obj = scenePtr->addModelObject(uuid);
          if(obj) {
            obj->name = objName;
            obj->pos.value = {0.0f, 0.0f, 0.0f};
            if(addCollision) {
              obj->addComponent(COMP_ID_COLL_MESH);
              Project::Component::CollMesh::setModel(obj->components.back(), uuid);
            }
            obj->addComponent(COMP_ID_BRUSH_BAKE);
            Project::Component::BrushBake::setBakeName(obj->components.back(), name);
            Project::Component::BrushBake::setAutoBake(obj->components.back(), autoBake);
            UndoRedo::getHistory().markChanged("Bake Brushes");
          }
        }
      }
      if(onDone)onDone();
    });

    return res;
  }

  bool bakeBeforeBuild(std::function<void()> continueBuild)
  {
    if(!ctx.project)return false;
    auto scene = ctx.project->getScenes().getLoadedScene();
    if(!scene)return false;

    std::vector<BrushRef> brushes{};
    collectBrushes(scene->getRootObject(), false, false, brushes);
    if(brushes.empty())return false;

    std::vector<std::pair<Project::Object*, Project::Component::Entry*>> outputs{};
    collectOutputs(scene->getRootObject(), outputs);

    std::vector<std::string> names{};
    if(outputs.empty()) {
      names.push_back(defaultBakeName(*scene)); // first build with brushes: bake + place once
    } else {
      for(auto &[obj, comp] : outputs) {
        if(comp->enabled.value && Project::Component::BrushBake::isAutoBake(*comp)) {
          names.push_back(Project::Component::BrushBake::getBakeName(*comp));
        }
      }
    }
    if(names.empty())return false;

    Utils::Logger::log("Baking brushes before build...");
    bool anyBaked = false;
    for(size_t i=0; i<names.size(); ++i) {
      BakeSettings settings{};
      settings.name = names[i];
      bool isLast = i == names.size() - 1;
      // the build itself starts after the last bake's reload/placement went through
      auto res = bake(*scene, settings, isLast ? continueBuild : std::function<void()>{});
      if(!res.success) {
        Utils::Logger::log("Brush bake failed: " + res.message, Utils::Logger::LEVEL_ERROR);
        if(isLast && anyBaked) {
          ctx.deferAction(continueBuild);
          return true;
        }
        if(isLast)return false;
      } else {
        anyBaked = true;
      }
    }
    return true;
  }

  void openBakePopup()
  {
    bakePopupRequested = true;
  }

  void drawBakePopup()
  {
    constexpr const char* POPUP_ID = "Bake Brushes##brushBake";
    if(bakePopupRequested) {
      bakePopupRequested = false;
      // default to the selection, if any brush is selected
      if(auto scene = ctx.project ? ctx.project->getScenes().getLoadedScene() : nullptr) {
        std::vector<BrushRef> sel{};
        collectBrushes(scene->getRootObject(), true, false, sel);
        bakeSettings.selectedOnly = !sel.empty();
        if(!bakeNameEdited) {
          snprintf(bakeNameBuf, sizeof(bakeNameBuf), "%s", defaultBakeName(*scene).c_str());
        }
      }
      ImGui::OpenPopup(POPUP_ID);
    }

    ImGui::SetNextWindowSize({420, 0}, ImGuiCond_Appearing);
    if(!ImGui::BeginPopupModal(POPUP_ID, nullptr, ImGuiWindowFlags_AlwaysAutoResize))return;

    auto scene = ctx.project ? ctx.project->getScenes().getLoadedScene() : nullptr;
    if(!scene) {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
    }

    ImGui::TextWrapped("Writes the brushes into a .glb model in the assets folder. "
      "It builds into the ROM like any model and can be opened in Blender. "
      "Baking again with the same name updates the model. "
      "The brushes stay in place for further iteration, the placed model is hidden in the viewport "
      "and re-baked automatically on every build.");
    ImGui::Separator();

    ImGui::SetNextItemWidth(220);
    if(ImGui::InputText("File name", bakeNameBuf, sizeof(bakeNameBuf)))bakeNameEdited = true;
    ImGui::TextDisabled("-> assets/%s.glb", sanitizeName(bakeNameBuf).c_str());

    int scope = bakeSettings.selectedOnly ? 1 : 0;
    ImGui::RadioButton("All brushes", &scope, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Selected brushes", &scope, 1);
    bakeSettings.selectedOnly = scope == 1;

    ImGui::Checkbox("Place model in scene (if not placed yet)", &bakeSettings.placeObject);
    ImGui::BeginDisabled(!bakeSettings.placeObject);
    ImGui::Checkbox("Add Collision-Mesh", &bakeSettings.addCollision);
    ImGui::EndDisabled();

    std::vector<BrushRef> brushes{};
    collectBrushes(scene->getRootObject(), bakeSettings.selectedOnly, false, brushes);
    uint32_t tris = 0;
    for(auto &b : brushes) {
      tris += Geo::triangleCount(Project::Component::Brush::getParams(*b.obj, *b.comp));
    }
    ImGui::Text("%d brush(es), %u triangles", (int)brushes.size(), tris);

    ImGui::Separator();
    ImGui::BeginDisabled(brushes.empty());
    if(ImGui::Button(ICON_MDI_EXPORT " Bake")) {
      bakeSettings.name = bakeNameBuf;
      auto res = bake(*scene, bakeSettings);
      Noti::add(res.success ? Noti::Type::SUCCESS : Noti::Type::ERROR, res.message);
      if(res.success)ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::Button("Cancel"))ImGui::CloseCurrentPopup();

    ImGui::EndPopup();
  }

  void showAllBrushes(Project::Scene &scene)
  {
    std::vector<BrushRef> brushes{};
    collectBrushes(scene.getRootObject(), false, true, brushes);
    for(auto &b : brushes)b.comp->enabled.value = true;
    UndoRedo::getHistory().markChanged("Show Brushes");
  }
}
