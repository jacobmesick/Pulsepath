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
  s.FontSizeBase = kFontSize;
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
  s.TabBarOverlineSize = 1.5f;
  s.DockingSeparatorSize = 2;
  s.WindowMenuButtonPosition = ImGuiDir_None;
  s.DisabledAlpha = 0.45f;
  s.ScaleAllSizes(scale);
  ImVec4* k = s.Colors;
  const ImVec4 bg = rgb(30, 30, 31), deep = rgb(20, 20, 21), field = rgb(45, 45, 47), line = rgb(11, 11, 12);
  const ImVec4 gold = ImGui::ColorConvertU32ToFloat4(kGold), bright = ImGui::ColorConvertU32ToFloat4(kGoldBright), dim = ImGui::ColorConvertU32ToFloat4(kGoldDim);
  auto goldAt = [&](float a) { return ImVec4(gold.x, gold.y, gold.z, a); };
  k[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(kText);
  k[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(kDim);
  k[ImGuiCol_WindowBg] = bg;
  k[ImGuiCol_PopupBg] = rgb(36, 36, 38, 0.99f);
  k[ImGuiCol_Border] = line;
  k[ImGuiCol_FrameBg] = field;
  k[ImGuiCol_FrameBgHovered] = rgb(56, 56, 58);
  k[ImGuiCol_FrameBgActive] = rgb(62, 61, 60);
  k[ImGuiCol_TitleBg] = k[ImGuiCol_TitleBgActive] = k[ImGuiCol_TitleBgCollapsed] = deep;
  k[ImGuiCol_MenuBarBg] = deep;
  k[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
  k[ImGuiCol_ScrollbarGrab] = rgb(64, 64, 66);
  k[ImGuiCol_ScrollbarGrabHovered] = k[ImGuiCol_ScrollbarGrabActive] = dim;
  k[ImGuiCol_CheckMark] = gold;
  k[ImGuiCol_SliderGrab] = gold;
  k[ImGuiCol_SliderGrabActive] = bright;
  k[ImGuiCol_Button] = field;
  k[ImGuiCol_ButtonHovered] = rgb(60, 60, 62);
  k[ImGuiCol_ButtonActive] = dim;
  k[ImGuiCol_Header] = goldAt(0.20f);
  k[ImGuiCol_HeaderHovered] = goldAt(0.28f);
  k[ImGuiCol_HeaderActive] = goldAt(0.40f);
  k[ImGuiCol_Separator] = rgb(62, 60, 56);
  k[ImGuiCol_SeparatorHovered] = k[ImGuiCol_SeparatorActive] = gold;
  k[ImGuiCol_Tab] = k[ImGuiCol_TabDimmed] = deep;
  k[ImGuiCol_TabHovered] = goldAt(0.28f);
  k[ImGuiCol_TabSelected] = k[ImGuiCol_TabDimmedSelected] = bg;
  k[ImGuiCol_TabSelectedOverline] = gold;
  k[ImGuiCol_TabDimmedSelectedOverline] = dim;
  k[ImGuiCol_DockingPreview] = goldAt(0.35f);
  k[ImGuiCol_TextSelectedBg] = goldAt(0.35f);
  k[ImGuiCol_DragDropTarget] = k[ImGuiCol_NavCursor] = gold;
}

ImU32 typeColor(Type t, float a) {
  int al = (int)(a * 255);
  return t == Type::Point ? IM_COL32(232, 176, 120, al) : t == Type::Shape ? IM_COL32(64, 196, 184, al) : t == Type::Color ? IM_COL32(222, 116, 156, al) : IM_COL32(206, 203, 194, al);
}
ImU32 color(Color c) { return ImGui::ColorConvertFloat4ToU32({c.r, c.g, c.b, c.a}); }

void tooltip(const char* text) {
  if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::PushFont(nullptr, kFontSize);
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(px(300));
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    ImGui::PopFont();
  }
}
ImU32 groupTint(int i) {
  static const ImU32 all[kTints] = {IM_COL32(74, 72, 68, 255), IM_COL32(134, 102, 44, 255), IM_COL32(126, 54, 42, 255), IM_COL32(104, 56, 92, 255),
                                    IM_COL32(58, 74, 120, 255), IM_COL32(32, 92, 92, 255), IM_COL32(62, 96, 52, 255)};
  return all[((i % kTints) + kTints) % kTints];
}
bool tintPicker(int& tint) {
  bool changed = false;
  float s = ImGui::GetFrameHeight();
  for (int i = 0; i < kTints; i++) {
    if (i) ImGui::SameLine(0, px(4));
    ImGui::PushID(i);
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("t", {s, s})) tint = i, changed = true;
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, {p.x + s, p.y + s}, groupTint(i), px(3));
    if (i == tint || ImGui::IsItemHovered()) dl->AddRect(p, {p.x + s, p.y + s}, i == tint ? kGold : kDim, px(3), 0, px(1.5f));
    ImGui::PopID();
  }
  return changed;
}
bool smallButton(const char* label, const char* tip, bool on) {
  if (on) ImGui::PushStyleColor(ImGuiCol_Button, kGoldDim);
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
    ImGui::PushFont(nullptr, kFontSize);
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
