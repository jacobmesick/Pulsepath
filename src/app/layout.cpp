// Where the panels sit: ready-made layouts, free dragging, and remembering the result.
#include <cstdlib>
#include <filesystem>

#include "app.h"
#include "imgui_internal.h"

namespace pp {
using ui::px;

static void build(ImGuiID root, Layout layout) {
  ImVec2 size = ImGui::GetMainViewport()->WorkSize;
  ImGui::DockBuilderRemoveNode(root);
  ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(root, size);
  ImGuiID rest = root, tools, props, nodes;
  tools = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, px(46) / size.x, nullptr, &rest);
  if (layout == Layout::Stacked) {  // a big canvas with everything else down the right side
    ImGuiID side = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.36f, nullptr, &rest);
    props = ImGui::DockBuilderSplitNode(side, ImGuiDir_Down, 0.45f, nullptr, &nodes);
  } else {
    props = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, px(310) / size.x, nullptr, &rest);
    nodes = ImGui::DockBuilderSplitNode(rest, layout == Layout::Below ? ImGuiDir_Down : ImGuiDir_Right, layout == Layout::Below ? 0.42f : 0.5f, nullptr, &rest);
  }
  ImGui::DockBuilderDockWindow("Tools", tools);
  ImGui::DockBuilderDockWindow("Canvas", rest);
  ImGui::DockBuilderDockWindow("Nodes", nodes);
  ImGui::DockBuilderDockWindow("Properties", props);
  ImGui::DockBuilderFinish(root);
}

void arrangePanels(App& a) {
  ImGuiID root = ImGui::GetID("dock");
  if (!ImGui::DockBuilderGetNode(root) && a.wantLayout == Layout::Count) a.wantLayout = Layout::Beside;
  if (a.wantLayout != Layout::Count) {
    build(root, a.wantLayout);
    a.wantLayout = Layout::Count;
    a.fitCanvas = a.fitGraph = true;
    ImGui::MarkIniSettingsDirty();
  }
  // The tool strip is not a panel: it keeps its place and nothing can be dropped on it.
  if (auto* w = ImGui::FindWindowByName("Tools"); w && w->DockNode && !w->DockNode->IsRootNode())
    w->DockNode->SetLocalFlags(w->DockNode->LocalFlags | (int)ImGuiDockNodeFlags_NoTabBar | (int)ImGuiDockNodeFlags_NoResizeX |
                               (int)ImGuiDockNodeFlags_NoDockingOverMe | (int)ImGuiDockNodeFlags_NoDockingSplit);
  ImGui::DockSpaceOverViewport(root);
}

std::string layoutPath() {
  namespace fs = std::filesystem;
#ifdef _WIN32
  const wchar_t* base = _wgetenv(L"APPDATA");
  if (!base) return "";
  fs::path dir = fs::path(base) / kAppName;
#else
  const char* base = getenv("HOME");
  if (!base) return "";
  fs::path dir = fs::path(base) / ".config" / kAppName;
#endif
  std::error_code e;
  fs::create_directories(dir, e);
  if (e) return "";
  auto u = (dir / "layout.ini").u8string();
  return std::string(u.begin(), u.end());
}
}  // namespace pp
