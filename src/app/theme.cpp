#include "app.h"
#include "font_data.h"
#include "imgui_internal.h"

namespace pp::ui {
ImFont* font = nullptr;
static float g_scale = 1;
float px(float v) { return v * g_scale; }

static ImVec4 rgb(int r, int g, int b, float a = 1) { return {r / 255.f, g / 255.f, b / 255.f, a}; }

void applyTheme(float scale) {
  g_scale = scale;
  ImGuiIO& io = ImGui::GetIO();
  ImFontConfig c;
  c.FontDataOwnedByAtlas = false;
  font = io.Fonts->AddFontFromMemoryTTF((void*)font_data, (int)font_data_size, 15, &c);
  ImGuiStyle& s = ImGui::GetStyle();
  s = ImGuiStyle();
  s.FontScaleDpi = scale;
  s.FontSizeBase = 15;
  s.WindowPadding = {10, 10};
  s.FramePadding = {7, 4};
  s.ItemSpacing = {8, 6};
  s.ItemInnerSpacing = {6, 4};
  s.FrameRounding = 3;
  s.GrabRounding = 3;
  s.PopupRounding = 5;
  s.WindowRounding = 0;
  s.TabRounding = 0;
  s.ScrollbarSize = 11;
  s.GrabMinSize = 5;
  s.SeparatorTextBorderSize = 1;
  s.SeparatorTextPadding = {0, 6};
  s.WindowBorderSize = 1;
  s.PopupBorderSize = 1;
  s.TabBarBorderSize = 1;
  s.TabBarOverlineSize = 0;
  s.DockingSeparatorSize = 2;
  s.WindowMenuButtonPosition = ImGuiDir_None;
  s.DisabledAlpha = 0.45f;
  s.ScaleAllSizes(scale);
  ImVec4* k = s.Colors;
  const ImVec4 bg = rgb(37, 38, 42), deep = rgb(27, 28, 31), field = rgb(52, 54, 60), line = rgb(18, 18, 20);
  k[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(kText);
  k[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(kDim);
  k[ImGuiCol_WindowBg] = bg;
  k[ImGuiCol_PopupBg] = rgb(44, 45, 50, 0.99f);
  k[ImGuiCol_Border] = line;
  k[ImGuiCol_FrameBg] = field;
  k[ImGuiCol_FrameBgHovered] = rgb(64, 66, 73);
  k[ImGuiCol_FrameBgActive] = rgb(70, 73, 81);
  k[ImGuiCol_TitleBg] = k[ImGuiCol_TitleBgActive] = k[ImGuiCol_TitleBgCollapsed] = deep;
  k[ImGuiCol_MenuBarBg] = deep;
  k[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
  k[ImGuiCol_ScrollbarGrab] = rgb(72, 75, 83);
  k[ImGuiCol_CheckMark] = rgb(235, 237, 240);
  k[ImGuiCol_SliderGrab] = rgb(150, 155, 166, 0.8f);
  k[ImGuiCol_SliderGrabActive] = rgb(210, 214, 222);
  k[ImGuiCol_Button] = field;
  k[ImGuiCol_ButtonHovered] = rgb(68, 71, 79);
  k[ImGuiCol_ButtonActive] = rgb(80, 84, 94);
  k[ImGuiCol_Header] = rgb(58, 61, 68);
  k[ImGuiCol_HeaderHovered] = rgb(68, 72, 80);
  k[ImGuiCol_HeaderActive] = rgb(78, 82, 92);
  k[ImGuiCol_Separator] = rgb(66, 69, 77);
  k[ImGuiCol_SeparatorHovered] = k[ImGuiCol_SeparatorActive] = rgb(77, 163, 255);
  k[ImGuiCol_Tab] = k[ImGuiCol_TabDimmed] = deep;
  k[ImGuiCol_TabHovered] = rgb(58, 61, 68);
  k[ImGuiCol_TabSelected] = k[ImGuiCol_TabDimmedSelected] = bg;
  k[ImGuiCol_DockingPreview] = rgb(77, 163, 255, 0.35f);
  k[ImGuiCol_TextSelectedBg] = rgb(77, 163, 255, 0.35f);
  k[ImGuiCol_NavCursor] = rgb(77, 163, 255);
}

ImU32 typeColor(Type t, float a) {
  int al = (int)(a * 255);
  return t == Type::Shape ? IM_COL32(64, 196, 184, al) : t == Type::Color ? IM_COL32(222, 116, 156, al) : IM_COL32(214, 184, 110, al);
}
ImU32 color(Color c) { return ImGui::ColorConvertFloat4ToU32({c.r, c.g, c.b, c.a}); }

void tooltip(const char* text) {
  if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(px(300));
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}
bool smallButton(const char* label, const char* tip, bool on) {
  if (on) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(92, 97, 108, 255));
  bool r = ImGui::Button(label);
  if (on) ImGui::PopStyleColor();
  tooltip(tip);
  return r;
}

bool valueWidget(const char* id, const Pin& p, Value& v, float width, float lo, float hi, bool slider) {
  ImGui::PushID(id);
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  if (p.type == Type::Color) {
    float c[4] = {v.c.r, v.c.g, v.c.b, v.c.a};
    ImGuiColorEditFlags f = ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_AlphaBar;
    if (ImGui::ColorButton("##c", {c[0], c[1], c[2], c[3]}, f | ImGuiColorEditFlags_NoTooltip, {width, ImGui::GetFrameHeight()}))
      ImGui::OpenPopup("pick");
    if (ImGui::BeginDragDropTarget()) {  // a swatch from the Palette strip
      if (auto* d = ImGui::AcceptDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_4F)) memcpy(&v.c, d->Data, sizeof v.c), changed = true;
      ImGui::EndDragDropTarget();
    }
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase);
    if (ImGui::BeginPopup("pick")) {
      ImGui::SetNextItemWidth(px(210));
      if (ImGui::ColorPicker4("##p", c, f | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_DisplayHex))
        v.c = {c[0], c[1], c[2], c[3]}, changed = true;
      ImGui::EndPopup();
    }
    ImGui::PopFont();
  } else if (p.kind == Pin::Toggle) {
    bool b = v.n >= 0.5f;
    if (ImGui::Checkbox("##b", &b)) v.n = b, changed = true;
  } else if (p.kind == Pin::Button) {
    if (ImGui::Button("Fire", {width, 0})) v.n = 1;  // momentary, so not an edit
  } else if (p.kind == Pin::Choice) {
    int i = std::clamp((int)std::lround(v.n), 0, (int)p.options.size() - 1);
    if (ImGui::BeginCombo("##o", p.options[i].c_str(), ImGuiComboFlags_HeightLarge)) {
      for (int k = 0; k < (int)p.options.size(); k++)
        if (ImGui::Selectable(p.options[k].c_str(), k == i)) v.n = (float)k, changed = true;
      ImGui::EndCombo();
    }
  } else if (p.kind == Pin::Int) {
    int i = (int)std::lround(v.n);
    bool c = slider ? ImGui::SliderInt("##i", &i, (int)lo, (int)hi) : ImGui::DragInt("##i", &i, std::max(0.05f, (hi - lo) / 400), (int)lo, 100000);
    if (c) v.n = (float)i, changed = true;
  } else {
    float range = std::fabs(hi - lo);
    // Plain numbers can be anything from 0.01 to 1000, so small ones move slowly.
    float speed = !*p.unit && range > 500 ? std::clamp(std::fabs(v.n) / 100, 0.01f, range / 500) : range / 500;
    int rounding = range > 50 ? 0 : ImGuiSliderFlags_NoRoundToFormat;  // keep what is stored equal to what is shown
    // Percent signs in units would be read as format codes; none are used.
    char fmt[32];
    snprintf(fmt, sizeof fmt, "%%.%df%s%s", shownDecimals(v.n, range, ImGui::GetActiveID() == ImGui::GetID("##f")), *p.unit ? " " : "", p.unit);
    bool c = slider ? ImGui::SliderFloat("##f", &v.n, lo, hi, fmt, rounding)
                    : ImGui::DragFloat("##f", &v.n, speed, 0, 0, fmt, rounding);
    changed |= c;
  }
  ImGui::PopID();
  return changed;
}
}  // namespace pp::ui
