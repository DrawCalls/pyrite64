/**
* @license MIT
*/
#include "../components.h"
#include "../../../context.h"
#include "../../../editor/imgui/helper.h"
#include "../../../editor/brushTools.h"
#include "../../../editor/imgui/notification.h"
#include "../../../utils/json.h"
#include "../../../utils/jsonBuilder.h"
#include "../../scene/scene.h"
#include "../../scene/sceneManager.h"
#include "../../project.h"

namespace Project::Component::BrushBake
{
  struct Data
  {
    PROP_STRING(bakeName);
    PROP_BOOL(autoBake);
    PROP_BOOL(showInEditor);
  };

  std::shared_ptr<void> init(Object &obj)
  {
    auto data = std::make_shared<Data>();
    data->bakeName.value = "blockout";
    data->autoBake.value = true;
    data->showInEditor.value = false;
    return data;
  }

  nlohmann::json serialize(const Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    return Utils::JSON::Builder{}
      .set(data.bakeName)
      .set(data.autoBake)
      .set(data.showInEditor)
      .doc;
  }

  std::shared_ptr<void> deserialize(nlohmann::json &doc)
  {
    auto data = std::make_shared<Data>();
    data->bakeName.value = doc.value("bakeName", std::string{"blockout"});
    Utils::JSON::readProp(doc, data->autoBake, true);
    Utils::JSON::readProp(doc, data->showInEditor, false);
    return data;
  }

  void draw(Object &obj, Entry &entry)
  {
    Data &data = *static_cast<Data*>(entry.data.get());
    if (ImTable::start("Comp", &obj)) {
      ImTable::add("Name", entry.name);
      ImTable::add("");
      ImGui::TextWrapped("This object's model is baked from the scene's brushes "
        "(assets/%s.glb). Move the brushes, not this object.", data.bakeName.value.c_str());

      ImTable::add("Bake on Build", data.autoBake.value);
      ImGui::SetItemTooltip("Re-bakes all brushes of the scene into this model before every build");
      ImTable::add("Show in Editor", data.showInEditor.value);
      ImGui::SetItemTooltip("Off: the baked model is hidden in the viewport, so it doesn't overlap the brushes");

      ImTable::add("");
      if(ImGui::Button(ICON_MDI_EXPORT " Bake Now")) {
        auto scene = ctx.project->getScenes().getLoadedScene();
        if(scene) {
          Editor::BrushTools::BakeSettings settings{};
          settings.name = data.bakeName.value;
          auto res = Editor::BrushTools::bake(*scene, settings);
          Editor::Noti::add(res.success ? Editor::Noti::Type::SUCCESS : Editor::Noti::Type::ERROR, res.message);
        }
      }
      ImTable::end();
    }
  }

  void build(Object&, Entry &, Build::SceneCtx &)
  {
    // Editor-only marker
  }

  const std::string& getBakeName(Entry &entry) {
    return static_cast<Data*>(entry.data.get())->bakeName.value;
  }

  void setBakeName(Entry &entry, const std::string &name) {
    static_cast<Data*>(entry.data.get())->bakeName.value = name;
  }

  bool isAutoBake(Entry &entry) {
    return static_cast<Data*>(entry.data.get())->autoBake.value;
  }

  void setAutoBake(Entry &entry, bool autoBake) {
    static_cast<Data*>(entry.data.get())->autoBake.value = autoBake;
  }

  bool isShownInEditor(Entry &entry) {
    return static_cast<Data*>(entry.data.get())->showInEditor.value;
  }
}
