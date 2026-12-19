/**
* @license MIT
*/
#include "groupMerge.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>

#include "imgui.h"
#include "IconsMaterialDesignIcons.h"
#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp"
#include "../context.h"
#include "../project/project.h"
#include "../project/assetManager.h"
#include "../project/scene/scene.h"
#include "../project/scene/object.h"
#include "../project/component/components.h"
#include "../utils/glbWriter.h"
#include "../utils/fs.h"
#include "../utils/hash.h"
#include "../utils/logger.h"
#include "imgui/notification.h"
#include "undoRedo.h"
#include "thumbnailCache.h"
#include "pages/parts/assetsBrowser.h"

#include "tiny3d/tools/gltf_importer/src/lib/cgltf.h"

namespace fs = std::filesystem;

namespace Editor::GroupMerge
{
  namespace
  {
    constexpr int COMP_ID_MODEL = 1;

    constexpr int COMP_ID_CODE = 0;

    // components that can move, animate or otherwise need the object to stay its own thing
    bool isDynamicComp(int id) {
      switch(id) {
        case 3:  // Camera
        case 7:  // Constraint
        case 9:  // Node Graph
        case 10: // Model (Animated)
        case 11: // Rigid-Body
        case 12: // Character-Body
        case 15: // Audio Listener
          return true;
        default: return false;
      }
    }

    // what the popup works on: a group (its children) or a multi-selection
    std::vector<uint32_t> popupRoots{};
    uint32_t popupParentUUID{0};
    std::string popupTitle{};
    char popupName[128]{};
    bool popupRequested{false};
    Settings popupSettings{};
    Analysis popupAnalysis{};
    bool popupDirty{true};

    std::string sanitizeName(const std::string &name)
    {
      std::string res{};
      for(char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
          || c == '-' || c == '_';
        res += ok ? c : '_';
      }
      return res.empty() ? std::string{"group"} : res;
    }

    const nlohmann::json& defaultMaterialJson()
    {
      static nlohmann::json json = [] {
        Project::Object dummy{};
        Project::Component::Entry entry{};
        entry.id = COMP_ID_MODEL;
        entry.data = Project::Component::TABLE[COMP_ID_MODEL].funcInit(dummy);
        return Project::Component::TABLE[COMP_ID_MODEL].funcSerialize(entry).value("material", nlohmann::json::object());
      }();
      return json;
    }

    struct ObjInfo
    {
      Project::Object *obj{};
      Project::Component::Entry *comp{};
      nlohmann::json compJson{};
      Project::AssetManagerEntry *asset{};
    };

    struct BucketBuild
    {
      Bucket bucket{};
      std::vector<ObjInfo> infos{};
    };

    // Walks the group and sorts every model object into a bucket or the skip list
    void collect(Project::Object &obj, Mode mode, std::vector<std::string> &order,
      std::unordered_map<std::string, BucketBuild> &buckets, std::vector<Skipped> &skipped)
    {
      auto &assets = ctx.project->getAssets();

      Project::Component::Entry *modelComp{};
      int modelCount = 0;
      for(auto &comp : obj.components) {
        if(comp.id == COMP_ID_MODEL) { modelComp = &comp; ++modelCount; }
      }

      auto recurse = [&] {
        for(auto &child : obj.children)collect(*child, mode, order, buckets, skipped);
      };

      if(!obj.enabled) {
        // inactive at runtime (with its children), may get enabled by code later
        if(modelComp)skipped.push_back({&obj, "object is disabled"});
        return;
      }
      if(obj.isPrefabInstance()) {
        skipped.push_back({&obj, "prefab instance (unpack it to merge)"});
        recurse();
        return;
      }
      if(!modelComp) { recurse(); return; }

      auto skip = [&](const std::string &reason) {
        skipped.push_back({&obj, reason});
        recurse();
      };

      if(modelCount > 1)return skip("has more than one Model component");
      if(!modelComp->enabled.value)return skip("Model component is disabled");

      for(auto &comp : obj.components) {
        if(comp.enabled.value && isDynamicComp(comp.id)) {
          return skip(std::string{"has a "} + Project::Component::TABLE[comp.id].name
            + " component (could move or change)");
        }
      }

      auto json = Project::Component::TABLE[COMP_ID_MODEL].funcSerialize(*modelComp);
      uint64_t modelUUID = json.value("model", (uint64_t)0);
      auto asset = assets.getEntryByUUID(modelUUID);
      if(!asset || asset->type != Project::FileType::MODEL_3D)return skip("model asset not found");
      if(!asset->path.ends_with(".glb") && !asset->path.ends_with(".gltf"))return skip("model is not a glTF file");
      if(!asset->model.t3dm.skeletons.empty() || !asset->model.t3dm.animations.empty()) {
        return skip("model has bones/animations");
      }
      if(!json.value("meshFilter", std::string{}).empty())return skip("uses a Mesh Filter");

      // Code stays on the original objects, so only objects running the same script(s) merge
      std::vector<uint64_t> scripts{};
      for(auto &comp : obj.components) {
        if(comp.id != COMP_ID_CODE || !comp.enabled.value)continue;
        auto codeJson = Project::Component::TABLE[COMP_ID_CODE].funcSerialize(comp);
        scripts.push_back(codeJson.value("script", (uint64_t)0));
      }
      std::sort(scripts.begin(), scripts.end());

      auto matJson = json.value("material", nlohmann::json::object());
      std::string key = std::to_string(json.value("layerIdx", 0u)) + "|"
        + (json.value("culling", false) ? "c" : "-");

      key += "|code";
      for(auto s : scripts)key += ":" + std::to_string(s);

      if(mode == Mode::PER_MODEL) {
        key += "|" + std::to_string(modelUUID) + "|" + matJson.dump();
      } else if(matJson != defaultMaterialJson()) {
        return skip("has material overrides (use 'Same model' mode)");
      }

      auto it = buckets.find(key);
      if(it == buckets.end()) {
        order.push_back(key);
        it = buckets.emplace(key, BucketBuild{}).first;
      }
      auto &b = it->second;
      b.infos.push_back({&obj, modelComp, json, asset});
      b.bucket.objects.push_back(&obj);
      if(!scripts.empty())b.bucket.hasCode = true;
      if(std::find(b.bucket.models.begin(), b.bucket.models.end(), modelUUID) == b.bucket.models.end()) {
        b.bucket.models.push_back(modelUUID);
        auto name = fs::path{asset->path}.stem().string();
        b.bucket.label += b.bucket.label.empty() ? name : (", " + name);
      }
      recurse();
    }

    uint32_t partCount(const Project::AssetManagerEntry &asset) {
      return (uint32_t)asset.model.t3dm.models.size();
    }

    uint32_t triCount(const Project::AssetManagerEntry &asset) {
      uint32_t res = 0;
      for(auto &m : asset.model.t3dm.models)res += m.triangles.size();
      return res;
    }

    Analysis analyzeInternal(const std::vector<Project::Object*> &roots, Mode mode, std::vector<BucketBuild> *buildsOut)
    {
      Analysis res{};
      if(!ctx.project)return res;

      std::vector<std::string> order{};
      std::unordered_map<std::string, BucketBuild> buckets{};
      for(auto root : roots)collect(*root, mode, order, buckets, res.skipped);

      for(auto &key : order)
      {
        auto &b = buckets[key];
        std::set<std::string> mats{};
        uint32_t partsBefore = 0;
        for(auto &info : b.infos) {
          partsBefore += partCount(*info.asset);
          b.bucket.triCount += triCount(*info.asset);
          for(auto &m : info.asset->model.t3dm.models) {
            if(!m.materialName.empty())mats.insert(m.materialName);
          }
        }
        b.bucket.materialCount = mats.size();
        res.drawsBefore += partsBefore;

        if(b.infos.size() < 2) {
          res.drawsAfter += partsBefore;
          res.singles.push_back(b.bucket);
        } else {
          res.drawsAfter += b.bucket.materialCount;
          res.buckets.push_back(b.bucket);
          if(buildsOut)buildsOut->push_back(std::move(b));
        }
      }
      return res;
    }

    // ---- glTF reading ----

    struct SrcMaterial
    {
      nlohmann::json extras{};  // texture names made absolute
      std::string texAbs{};     // preview texture (pbr), absolute, optional
      glm::vec4 baseColor{1.0f};
    };

    struct SrcPrim
    {
      std::string material{};
      std::vector<glm::vec3> pos{}, norm{};
      std::vector<glm::vec4> color{};
      std::vector<glm::vec2> uv{};
      std::vector<uint32_t> indices{};
    };

    struct SrcModel
    {
      std::vector<SrcPrim> prims{};
      std::map<std::string, SrcMaterial> materials{};
    };

    void forEachTexName(nlohmann::json &extras, const std::function<void(nlohmann::json &name)> &fn)
    {
      for(const char* matKey : {"f3d_mat", "f3d_mat.001"}) {
        if(!extras.contains(matKey) || !extras[matKey].is_object())continue;
        auto &mat = extras[matKey];
        for(const char* texKey : {"tex0", "tex1"}) {
          if(!mat.contains(texKey) || !mat[texKey].is_object())continue;
          auto &tex = mat[texKey];
          if(!tex.contains("tex") || !tex["tex"].is_object())continue;
          if(!tex["tex"].contains("name") || !tex["tex"]["name"].is_string())continue;
          fn(tex["tex"]["name"]);
        }
      }
    }

    bool isAbsPath(const std::string &p) {
      return !p.empty() && (p[0] == '/' || fs::path{p}.is_absolute());
    }

    bool loadSource(const std::string &path, SrcModel &out, std::string &err)
    {
      cgltf_options options{};
      cgltf_data* data = nullptr;
      if(cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        err = "Could not read " + path;
        return false;
      }
      if(cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        cgltf_free(data);
        err = "Could not load the buffers of " + path;
        return false;
      }

      fs::path baseDir = fs::path{path}.parent_path();

      for(size_t n=0; n<data->nodes_count; ++n)
      {
        auto node = &data->nodes[n];
        if(!node->mesh)continue;
        if(node->name && std::string(node->name).starts_with("fast64_f3d_material_library"))continue;

        glm::mat4 world{1.0f};
        cgltf_node_transform_world(node, glm::value_ptr(world));
        glm::mat3 normMat = glm::transpose(glm::inverse(glm::mat3(world)));
        bool flip = glm::determinant(glm::mat3(world)) < 0.0f;

        for(size_t p=0; p<node->mesh->primitives_count; ++p)
        {
          auto prim = &node->mesh->primitives[p];
          if(prim->type != cgltf_primitive_type_triangles)continue;
          // no material: collision-only geometry, not drawn
          if(!prim->material || !prim->material->name || !prim->material->name[0])continue;

          std::string matName = prim->material->name;
          if(!out.materials.contains(matName))
          {
            SrcMaterial mat{};
            if(prim->material->extras.data) {
              try {
                mat.extras = nlohmann::json::parse(prim->material->extras.data);
              } catch(...) {}
            }
            forEachTexName(mat.extras, [&](nlohmann::json &name) {
              std::string s = name.get<std::string>();
              if(!isAbsPath(s))name = (baseDir / fs::path{s}).lexically_normal().generic_string();
            });
            if(prim->material->has_pbr_metallic_roughness) {
              auto &pbr = prim->material->pbr_metallic_roughness;
              mat.baseColor = glm::make_vec4(pbr.base_color_factor);
              auto tex = pbr.base_color_texture.texture;
              if(tex && tex->image && tex->image->uri && !std::string{tex->image->uri}.starts_with("data:")) {
                std::string uri = tex->image->uri;
                cgltf_decode_uri(uri.data());
                uri = uri.c_str();
                mat.texAbs = isAbsPath(uri) ? uri : (baseDir / fs::path{uri}).lexically_normal().generic_string();
              }
            }
            out.materials[matName] = mat;
          }

          cgltf_accessor *accPos{}, *accNorm{}, *accCol{}, *accUV{};
          for(size_t a=0; a<prim->attributes_count; ++a) {
            auto &attr = prim->attributes[a];
            if(attr.type == cgltf_attribute_type_position)accPos = attr.data;
            if(attr.type == cgltf_attribute_type_normal)accNorm = attr.data;
            if(attr.type == cgltf_attribute_type_color && attr.index == 0)accCol = attr.data;
            if(attr.type == cgltf_attribute_type_texcoord && attr.index == 0)accUV = attr.data;
          }
          if(!accPos)continue;

          SrcPrim sp{.material = matName};
          size_t count = accPos->count;
          sp.pos.resize(count); sp.norm.resize(count, {0,1,0});
          sp.color.resize(count, glm::vec4{1.0f}); sp.uv.resize(count, glm::vec2{0.0f});

          for(size_t v=0; v<count; ++v) {
            glm::vec3 pos{0.0f};
            cgltf_accessor_read_float(accPos, v, glm::value_ptr(pos), 3);
            sp.pos[v] = glm::vec3(world * glm::vec4(pos, 1.0f));
            if(accNorm) {
              glm::vec3 nrm{0,1,0};
              cgltf_accessor_read_float(accNorm, v, glm::value_ptr(nrm), 3);
              sp.norm[v] = glm::normalize(normMat * nrm);
            }
            if(accCol) {
              glm::vec4 col{1.0f};
              cgltf_accessor_read_float(accCol, v, glm::value_ptr(col), cgltf_num_components(accCol->type));
              sp.color[v] = col;
            }
            if(accUV)cgltf_accessor_read_float(accUV, v, glm::value_ptr(sp.uv[v]), 2);
          }

          if(prim->indices) {
            sp.indices.resize(prim->indices->count);
            for(size_t i=0; i<prim->indices->count; ++i) {
              sp.indices[i] = (uint32_t)cgltf_accessor_read_index(prim->indices, i);
            }
          } else {
            sp.indices.resize(count);
            for(size_t i=0; i<count; ++i)sp.indices[i] = i;
          }
          sp.indices.resize(sp.indices.size() / 3 * 3);
          if(flip) {
            for(size_t i=0; i<sp.indices.size(); i+=3)std::swap(sp.indices[i+1], sp.indices[i+2]);
          }
          out.prims.push_back(std::move(sp));
        }
      }

      cgltf_free(data);
      return true;
    }

    fs::path uniquePath(const fs::path &dir, const std::string &base)
    {
      fs::path p = dir / (base + ".glb");
      for(int i=2; fs::exists(p); ++i) {
        p = dir / (base + "_" + std::to_string(i) + ".glb");
      }
      return p;
    }

    // assets/<MERGE_DIR>, reusing an existing folder with different casing ("merged").
    // Windows ignores the case on disk but the asset manager compares paths exactly.
    std::string findMergeDir(const fs::path &assetDir)
    {
      std::error_code ec{};
      for(auto &e : fs::directory_iterator(assetDir, ec)) {
        if(!e.is_directory(ec))continue;
        std::string name = e.path().filename().string();
        std::string a = name, b = MERGE_DIR;
        std::transform(a.begin(), a.end(), a.begin(), ::tolower);
        std::transform(b.begin(), b.end(), b.begin(), ::tolower);
        if(a == b)return name;
      }
      return MERGE_DIR;
    }

    struct PlacedOutput
    {
      uint64_t uuid{};
      std::string dirName{};
      std::string path{};
      std::string name{};
      nlohmann::json compJson{};
      std::vector<uint32_t> sources{};
    };
  }

  std::vector<Project::Object*> resolveRoots(Project::Scene &scene, const std::vector<uint32_t> &uuids)
  {
    std::vector<Project::Object*> objs{};
    for(auto uuid : uuids) {
      if(auto obj = scene.getObjectByUUID(uuid))objs.push_back(obj.get());
    }
    // a selected object inside another selected one is already covered by its parent
    std::vector<Project::Object*> res{};
    for(auto obj : objs) {
      bool covered = false;
      for(auto p = obj->parent; p && !covered; p = p->parent) {
        covered = std::find(objs.begin(), objs.end(), p) != objs.end();
      }
      if(!covered)res.push_back(obj);
    }
    return res;
  }

  Analysis analyze(const std::vector<Project::Object*> &roots, Mode mode) {
    return analyzeInternal(roots, mode, nullptr);
  }

  std::string outputName(const std::string &name, const Bucket &bucket, size_t bucketCount)
  {
    std::string base = sanitizeName(name.empty() ? bucket.label : name);
    if(bucketCount <= 1)return base;
    return base + "_" + sanitizeName(bucket.models.size() == 1 ? bucket.label : std::string{"all"});
  }

  bool merge(Project::Scene &scene, const std::vector<Project::Object*> &roots, uint32_t parentUUID,
    const std::string &name, const Settings &settings, std::string &message)
  {
    if(!ctx.project) { message = "No project loaded"; return false; }

    std::vector<BucketBuild> builds{};
    auto analysis = analyzeInternal(roots, settings.mode, &builds);
    if(builds.empty()) {
      message = "Nothing to merge: no two objects share the same model and settings";
      return false;
    }

    auto &assets = ctx.project->getAssets();
    std::string dirName = findMergeDir(fs::path{ctx.project->getPath()} / "assets");
    fs::path outDir = fs::path{ctx.project->getPath()} / "assets" / dirName;
    std::error_code ec{};
    fs::create_directories(outDir, ec);

    std::unordered_map<uint64_t, SrcModel> sources{};
    std::vector<PlacedOutput> outputs{};
    uint32_t objCount = 0;

    for(auto &build : builds)
    {
      std::string baseName = outputName(name, build.bucket, builds.size());
      fs::path filePath = uniquePath(outDir, baseName);
      fs::path fileDir = filePath.parent_path();

      std::vector<Utils::Glb::Material> materials{};
      std::map<std::string, int> matIndex{};            // output name -> index
      std::map<std::pair<uint64_t, std::string>, int> srcToOut{};
      nlohmann::json savedMats = nlohmann::json::object();
      Utils::Glb::Mesh mesh{.name = baseName};

      for(auto &info : build.infos)
      {
        uint64_t modelUUID = info.compJson.value("model", (uint64_t)0);
        auto srcIt = sources.find(modelUUID);
        if(srcIt == sources.end()) {
          SrcModel src{};
          if(!loadSource(info.asset->path, src, message))return false;
          srcIt = sources.emplace(modelUUID, std::move(src)).first;
        }
        auto &src = srcIt->second;

        auto trans = info.obj->getAuthoredTrans();
        glm::mat4 objMat = glm::translate(glm::mat4{1.0f}, trans.pos) * glm::mat4_cast(trans.rot)
          * glm::scale(glm::mat4{1.0f}, trans.scale);
        glm::mat3 normMat = glm::transpose(glm::inverse(glm::mat3(objMat)));
        bool flip = glm::determinant(glm::mat3(objMat)) < 0.0f;

        for(auto &sp : src.prims)
        {
          auto key = std::make_pair(modelUUID, sp.material);
          auto mIt = srcToOut.find(key);
          if(mIt == srcToOut.end())
          {
            auto &srcMat = src.materials[sp.material];
            Utils::Glb::Material mat{};
            mat.baseColor = srcMat.baseColor;
            mat.extras = srcMat.extras;
            forEachTexName(mat.extras, [&](nlohmann::json &name) {
              name = fs::path{name.get<std::string>()}.lexically_relative(fileDir).generic_string();
            });
            if(!srcMat.texAbs.empty()) {
              mat.texUri = fs::path{srcMat.texAbs}.lexically_relative(fileDir).generic_string();
            }

            // same name + same data = same material (shared between models)
            std::string outName = sp.material;
            for(int i=2; ; ++i) {
              auto existing = matIndex.find(outName);
              if(existing == matIndex.end())break;
              if(materials[existing->second].extras == mat.extras)break;
              outName = sp.material + "_" + std::to_string(i);
            }
            mat.name = outName;

            auto existing = matIndex.find(outName);
            if(existing != matIndex.end()) {
              mIt = srcToOut.emplace(key, existing->second).first;
            } else {
              int idx = (int)materials.size();
              materials.push_back(mat);
              mesh.prims.push_back({.material = idx});
              matIndex[outName] = idx;
              mIt = srcToOut.emplace(key, idx).first;

              // material settings from the model editor (texture format etc.)
              auto &srcSaved = info.asset->conf.data;
              if(srcSaved.contains("materials") && srcSaved["materials"].contains(sp.material)) {
                savedMats[outName] = srcSaved["materials"][sp.material];
              }
            }
          }

          auto &prim = mesh.prims[mIt->second];
          uint32_t base = prim.pos.size();
          for(size_t v=0; v<sp.pos.size(); ++v) {
            prim.pos.push_back(glm::vec3(objMat * glm::vec4(sp.pos[v], 1.0f)));
            prim.norm.push_back(glm::normalize(normMat * sp.norm[v]));
            prim.color.push_back(sp.color[v]);
            prim.uv.push_back(sp.uv[v]);
          }
          for(size_t i=0; i<sp.indices.size(); i+=3) {
            prim.indices.push_back(base + sp.indices[i]);
            prim.indices.push_back(base + sp.indices[flip ? i+2 : i+1]);
            prim.indices.push_back(base + sp.indices[flip ? i+1 : i+2]);
          }
        }
      }

      auto glb = Utils::Glb::write({mesh}, materials);
      {
        std::ofstream file{filePath, std::ios::binary | std::ios::trunc};
        if(!file) {
          message = "Could not write file: " + filePath.string();
          return false;
        }
        file.write((const char*)glb.data(), (std::streamsize)glb.size());
      }

      // asset settings: culling needs a BVH, keep the material settings of the sources
      Project::AssetConf conf{};
      conf.uuid = Utils::Hash::randomU64();
      conf.baseScale = 16;
      conf.gltfBVH = build.infos.front().compJson.value("culling", false);
      conf.data["materials"] = savedMats;
      Utils::FS::saveTextFile(filePath.string() + ".conf", conf.serialize());

      PlacedOutput out{};
      out.uuid = conf.uuid;
      out.dirName = dirName;
      out.path = filePath.string();
      out.name = build.bucket.label + " (merged x" + std::to_string(build.infos.size()) + ")";
      out.compJson = build.infos.front().compJson;
      out.compJson["meshFilter"] = "";
      if(settings.mode == Mode::ALL)out.compJson["material"] = defaultMaterialJson();
      for(auto &info : build.infos)out.sources.push_back(info.obj->uuid);
      objCount += build.infos.size();
      outputs.push_back(std::move(out));
    }

    message = "Merged " + std::to_string(objCount) + " objects into " + std::to_string(outputs.size())
      + " object(s), model draws " + std::to_string(analysis.drawsBefore) + " -> "
      + std::to_string(analysis.drawsAfter);
    Utils::Logger::log("Group merge: " + message);

    // asset reload frees GPU resources, so place the objects between frames
    auto *scenePtr = &scene;
    bool keepOriginals = settings.keepOriginals;
    ctx.deferAction([scenePtr, parentUUID, outputs, keepOriginals]()
    {
      auto &assets = ctx.project->getAssets();
      assets.reload();

      Project::Object *group = &scenePtr->getRootObject();
      if(parentUUID) {
        if(auto p = scenePtr->getObjectByUUID(parentUUID))group = p.get();
      }

      std::vector<uint32_t> selection{};
      for(auto &out : outputs)
      {
        // look up by the UUID we wrote into the .conf, paths can differ in casing/separators
        auto entry = assets.getEntryByUUID(out.uuid);
        if(!entry)entry = assets.getByPath(out.path);
        if(!entry) {
          Noti::add(Noti::Type::ERROR, "Merged model was not picked up by the asset manager: " + out.path
            + "\nThe original objects were left unchanged.");
          continue;
        }
        if(entry->model.t3dm.models.empty()) {
          Noti::add(Noti::Type::ERROR, "Merged model could not be imported (see Log): " + out.path
            + "\nThe original objects were left unchanged.");
          continue;
        }

        auto obj = scenePtr->addObject(*group);
        if(!obj)continue;
        obj->name = out.name;
        obj->pos.value = {0.0f, 0.0f, 0.0f};
        obj->rot.value = glm::quat(glm::vec3(0.0f));
        obj->scale.value = {1.0f, 1.0f, 1.0f};
        obj->addComponent(COMP_ID_MODEL);
        auto json = out.compJson;
        json["model"] = entry->getUUID();
        auto &comp = obj->components.back();
        comp.data = Project::Component::TABLE[COMP_ID_MODEL].funcDeserialize(json);
        selection.push_back(obj->uuid);

        for(uint32_t srcUUID : out.sources)
        {
          auto src = scenePtr->getObjectByUUID(srcUUID);
          if(!src)continue;
          bool onlyModel = src->children.empty() && std::all_of(src->components.begin(), src->components.end(),
            [](const auto &c) { return c.id == COMP_ID_MODEL; });

          if(keepOriginals) {
            if(onlyModel) {
              src->enabled = false;
            } else {
              for(auto &c : src->components)if(c.id == COMP_ID_MODEL)c.enabled.value = false;
            }
          } else if(onlyModel) {
            scenePtr->removeObject(*src);
          } else {
            std::vector<uint64_t> modelComps{};
            for(auto &c : src->components)if(c.id == COMP_ID_MODEL)modelComps.push_back(c.uuid);
            for(auto uuid : modelComps)src->removeComponent(uuid);
          }
        }
      }

      if(!selection.empty())ctx.setObjectSelection(selection.front());
      // show the new model in the asset browser + inspector
      if(auto first = outputs.empty() ? nullptr : assets.getEntryByUUID(outputs.front().uuid)) {
        AssetsBrowser::focusAsset(first->getUUID(), "assets/" + outputs.front().dirName);
      }
      UndoRedo::getHistory().markChanged("Merge Group");
    });

    return true;
  }

  void openPopup(uint32_t groupUUID)
  {
    auto scene = ctx.project ? ctx.project->getScenes().getLoadedScene() : nullptr;
    auto group = scene ? scene->getObjectByUUID(groupUUID) : nullptr;
    if(!group)return;

    popupRoots.clear();
    for(auto &child : group->children)popupRoots.push_back(child->uuid);
    popupParentUUID = groupUUID;
    popupTitle = "the objects in '" + group->name + "'";
    snprintf(popupName, sizeof(popupName), "%s", sanitizeName(group->name).c_str());
    popupRequested = true;
    popupDirty = true;
  }

  void openPopupForSelection()
  {
    auto scene = ctx.project ? ctx.project->getScenes().getLoadedScene() : nullptr;
    if(!scene)return;
    auto roots = resolveRoots(*scene, ctx.selObjectUUIDs);
    if(roots.empty())return;

    // merged object goes next to the selection (if it all shares one parent)
    Project::Object *parent = roots.front()->parent;
    for(auto obj : roots) {
      if(obj->parent != parent) { parent = nullptr; break; }
    }
    popupParentUUID = (parent && parent->parent) ? parent->uuid : 0;

    popupRoots.clear();
    for(auto obj : roots)popupRoots.push_back(obj->uuid);
    popupTitle = std::to_string(roots.size()) + " selected objects";
    snprintf(popupName, sizeof(popupName), "%s", sanitizeName(roots.front()->name).c_str());
    popupRequested = true;
    popupDirty = true;
  }

  void drawPopup()
  {
    constexpr const char* POPUP_ID = "Merge into One Draw Call##groupMerge";
    if(popupRequested) {
      popupRequested = false;
      ImGui::OpenPopup(POPUP_ID);
    }

    ImGui::SetNextWindowSize({520, 0}, ImGuiCond_Appearing);
    if(!ImGui::BeginPopupModal(POPUP_ID, nullptr, ImGuiWindowFlags_AlwaysAutoResize))return;

    auto scene = ctx.project ? ctx.project->getScenes().getLoadedScene() : nullptr;
    if(!scene) {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
    }
    auto roots = resolveRoots(*scene, popupRoots);

    ImGui::TextWrapped("Merges the static models of %s into one object per set of identical objects. "
      "The merged model is saved to assets/%s/ and placed at 0,0,0, with each material drawn once "
      "instead of once per object. Undo (Ctrl+Z) restores the originals.", popupTitle.c_str(), MERGE_DIR);
    ImGui::Separator();

    ImGui::SetNextItemWidth(260);
    ImGui::InputText("Name", popupName, sizeof(popupName));
    ImGui::SetItemTooltip("File name of the merged model (and the prefix if several get merged)");

    int mode = (int)popupSettings.mode;
    if(ImGui::RadioButton("Same model + textures", &mode, 0))popupDirty = true;
    ImGui::SetItemTooltip("One merged object per model. Objects only merge if model, material settings,\n"
      "draw-layer and culling all match, so every merged object keeps the same look.");
    ImGui::SameLine();
    if(ImGui::RadioButton("Everything into one", &mode, 1))popupDirty = true;
    ImGui::SetItemTooltip("All models into one object. Different materials still cost one draw each.");
    popupSettings.mode = (Mode)mode;

    ImGui::SameLine();
    if(ImGui::SmallButton(ICON_MDI_REFRESH " Check again"))popupDirty = true;

    if(popupDirty) {
      popupAnalysis = analyze(roots, popupSettings.mode);
      popupDirty = false;
    }
    auto &an = popupAnalysis;

    ImGui::Spacing();
    if(an.buckets.empty()) {
      ImGui::TextColored({1.0f, 0.6f, 0.4f, 1.0f}, ICON_MDI_ALERT " Nothing to merge");
    } else {
      uint32_t objs = 0;
      for(auto &b : an.buckets)objs += b.objects.size();
      ImGui::TextColored({0.5f, 1.0f, 0.5f, 1.0f}, ICON_MDI_CHECK " %u objects -> %d merged object(s)",
        objs, (int)an.buckets.size());
      ImGui::SameLine();
      ImGui::TextDisabled("(model draws %u -> %u)", an.drawsBefore, an.drawsAfter);

      bool anyCode = false;
      constexpr float THUMB = 56.0f;
      if(ImGui::BeginTable("merge", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Preview");
        ImGui::TableSetupColumn("Model -> merged file", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Objects");
        ImGui::TableSetupColumn("Materials");
        ImGui::TableSetupColumn("Triangles");
        ImGui::TableHeadersRow();
        for(size_t i=0; i<an.buckets.size(); ++i) {
          auto &b = an.buckets[i];
          anyCode |= b.hasCode;
          ImGui::PushID((int)i);
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          SDL_GPUTexture* thumb = (ctx.thumbnails && !b.models.empty())
            ? ctx.thumbnails->getModelTexture(b.models.front()) : nullptr;
          if(thumb) {
            // hovering spins the turntable, same as in the asset browser
            ImVec2 pos = ImGui::GetCursorScreenPos();
            ImVec2 uv0{0,0}, uv1{1,1};
            ctx.thumbnails->getScrubUV(pos, {pos.x + THUMB, pos.y + THUMB}, uv0, uv1);
            ImGui::Image(ImTextureRef(thumb), {THUMB, THUMB}, uv0, uv1);
          } else {
            ImGui::Dummy({THUMB, THUMB});
          }
          ImGui::TableNextColumn();
          ImGui::TextUnformatted(b.label.c_str());
          if(b.hasCode) {
            ImGui::SameLine();
            ImGui::TextDisabled(ICON_MDI_LANGUAGE_CPP);
            ImGui::SetItemTooltip("Same script on all of them, the originals keep it (see below)");
          }
          ImGui::TextDisabled(ICON_MDI_ARROW_RIGHT " assets/%s/%s.glb", MERGE_DIR,
            outputName(popupName, b, an.buckets.size()).c_str());
          ImGui::TableNextColumn(); ImGui::Text("%d", (int)b.objects.size());
          ImGui::TableNextColumn(); ImGui::Text("%u", b.materialCount);
          ImGui::TableNextColumn(); ImGui::Text("%u", b.triCount);
          ImGui::PopID();
        }
        ImGui::EndTable();
      }

      if(anyCode) {
        ImGui::TextWrapped(ICON_MDI_INFORMATION_OUTLINE " Objects with code keep their Code component and position, "
          "only their model moves into the merged object. The merged model itself is static: "
          "code that moves, hides or swaps the model won't affect it.");
      }
    }

    size_t notMerged = an.skipped.size() + an.singles.size();
    if(notMerged > 0) {
      std::string header = "Not merged (" + std::to_string(notMerged) + ")###notMerged";
      if(ImGui::CollapsingHeader(header.c_str())) {
        for(auto &s : an.skipped) {
          ImGui::BulletText("%s: %s", s.obj->name.c_str(), s.reason.c_str());
        }
        for(auto &s : an.singles) {
          for(auto obj : s.objects) {
            ImGui::BulletText("%s: only one object with these settings", obj->name.c_str());
          }
        }
      }
    }

    ImGui::Checkbox("Keep originals (disabled)", &popupSettings.keepOriginals);
    ImGui::SetItemTooltip("Off: objects that only had a model are deleted, others just lose their Model component.\n"
      "On: they are disabled instead, so they can be re-enabled and merged again later.");

    ImGui::Separator();
    ImGui::BeginDisabled(an.buckets.empty());
    if(ImGui::Button(ICON_MDI_VECTOR_COMBINE " Merge")) {
      std::string msg{};
      bool ok = merge(*scene, roots, popupParentUUID, popupName, popupSettings, msg);
      Noti::add(ok ? Noti::Type::SUCCESS : Noti::Type::ERROR, msg);
      if(ok)ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::Button("Cancel"))ImGui::CloseCurrentPopup();

    ImGui::EndPopup();
  }
}
