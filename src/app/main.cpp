#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "imgui_internal.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace pp;

static void fail(const char* text) {
#ifdef _WIN32
  MessageBoxA(nullptr, text, kAppName, MB_ICONERROR);
#endif
  fprintf(stderr, "%s\n", text);
}

static void dockLayout(ImGuiID root) {  // first run: canvas with the nodes beside it
  ImGui::DockBuilderRemoveNode(root);
  ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(root, ImGui::GetMainViewport()->WorkSize);
  float w = ImGui::GetMainViewport()->WorkSize.x;
  ImGuiID tools, props, nodes, rest = root;
  tools = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, ui::px(46) / w, nullptr, &rest);
  props = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, ui::px(310) / w, nullptr, &rest);
  nodes = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.5f, nullptr, &rest);
  ImGui::DockBuilderGetNode(tools)->LocalFlags |= (int)ImGuiDockNodeFlags_NoTabBar | (int)ImGuiDockNodeFlags_NoResize;
  ImGui::DockBuilderDockWindow("Tools", tools);
  ImGui::DockBuilderDockWindow("Canvas", rest);
  ImGui::DockBuilderDockWindow("Nodes", nodes);
  ImGui::DockBuilderDockWindow("Properties", props);
  ImGui::DockBuilderFinish(root);
}

int main(int argc, char** argv) {
  // Automation flags, used by the tests: --test-beat, --frames N, --shot file.png, --size WxH, --output, --empty
  const char* shot = nullptr;
  int frames = 0, width = 1600, height = 900;
  bool testBeat = false, output = false, empty = false;
  std::string openPath, pngPath, svgPath;
  for (int i = 1; i < argc; i++) {
    auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
    if (!strcmp(argv[i], "--test-beat")) testBeat = true;
    else if (!strcmp(argv[i], "--output")) output = true;
    else if (!strcmp(argv[i], "--empty")) empty = true;
    else if (!strcmp(argv[i], "--frames")) frames = atoi(next());
    else if (!strcmp(argv[i], "--shot")) shot = next();
    else if (!strcmp(argv[i], "--png")) pngPath = next();
    else if (!strcmp(argv[i], "--svg")) svgPath = next();
    else if (!strcmp(argv[i], "--size")) sscanf(next(), "%dx%d", &width, &height);
    else openPath = argv[i];
  }
  glfwSetErrorCallback([](int, const char* m) { fprintf(stderr, "GLFW: %s\n", m); });
  if (!glfwInit()) return fail("The window system could not start."), 1;
  GLFWwindow* window = nullptr;
  for (auto [major, minor] : {std::pair{4, 6}, {4, 5}, {4, 2}}) {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    glfwWindowHint(GLFW_MAXIMIZED, !shot && !frames && argc == 1);
    if ((window = glfwCreateWindow(width, height, kAppName, nullptr, nullptr))) break;
  }
  if (!window) return fail("This graphics driver is too old. OpenGL 4.2 or newer is needed."), 1;
  glfwMakeContextCurrent(window);
  glfwSwapInterval(frames ? 0 : 1);

  {
    App app;
    if (!app.renderer.init([](const char* n) { return (void*)glfwGetProcAddress(n); })) return fail(app.renderer.error()), 1;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard * 0;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigDockingWithShift = true;
    io.IniFilename = nullptr;
    float sx = 1, sy = 1;
    glfwGetWindowContentScale(window, &sx, &sy);
    ui::applyTheme(std::clamp(sx, 1.f, 4.f));
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 420 core");

    app.newScene(!empty);
    if (!openPath.empty()) app.open(openPath);
    app.outputOnly = output;
    app.sources = app.capture.sources();
    if (testBeat || !app.capture.start(app.sources.front())) {
      std::string why = app.capture.error();
      app.capture.start(app.sources.back());
      if (!testBeat) app.say(why + " Using the test beat instead.");
    }

    std::vector<float> samples(kFftSize);
    double last = glfwGetTime();
    bool wasOutput = false;
    int px_ = 0, py_ = 0, pw = width, ph = height, n = 0;
    std::string title;
    while (!glfwWindowShouldClose(window) && (!frames || n++ < frames)) {
      glfwPollEvents();
      double now = glfwGetTime();
      float dt = frames ? 1 / 60.f : (float)std::min(now - last, 0.1);
      last = now;

      // --- signals in ---
      FrameContext& f = app.frame;
      f.dt = dt;
      f.time += dt;
      f.bpm = app.graph.bpm;
      f.beats += dt * f.bpm / 60;
      f.width = app.graph.width, f.height = app.graph.height;
      app.capture.latest(samples.data(), dt);
      f.audio = app.analyzer.process(samples.data(), app.capture.sampleRate(), dt);
      for (auto& e : app.midi.poll(now)) {
        (e.note ? f.midi.note : f.midi.cc)[e.channel][e.number] = e.value;
        app.graph.midiMessage(e.channel, e.number, e.value, e.note);
      }
      app.graph.evaluate(f);

      // --- interface ---
      ImGui_ImplOpenGL3_NewFrame();
      ImGui_ImplGlfw_NewFrame();
      ImGui::NewFrame();
      handleShortcuts(app);
      if (app.outputOnly) drawOutputOnly(app);
      else {
        drawMenuBar(app);
        ImGuiID dock = ImGui::GetID("dock");
        if (!ImGui::DockBuilderGetNode(dock)) dockLayout(dock);
        ImGui::DockSpaceOverViewport(dock, nullptr, ImGuiDockNodeFlags_NoUndocking);
        drawToolbar(app);
        drawCanvas(app);
        drawGraph(app);
        drawProperties(app);
      }
      app.settleUndo(ImGui::IsMouseDown(0) || ImGui::IsAnyItemActive());
      if (app.outputOnly != wasOutput && !frames) {
        wasOutput = app.outputOnly;
        if (wasOutput) {
          glfwGetWindowPos(window, &px_, &py_), glfwGetWindowSize(window, &pw, &ph);
          // Use the screen the window is on.
          int count;
          GLFWmonitor** m = glfwGetMonitors(&count);
          GLFWmonitor* best = glfwGetPrimaryMonitor();
          for (int i = 0; i < count; i++) {
            int mx, my;
            glfwGetMonitorPos(m[i], &mx, &my);
            auto* mode = glfwGetVideoMode(m[i]);
            int cx = px_ + pw / 2, cy = py_ + ph / 2;
            if (cx >= mx && cx < mx + mode->width && cy >= my && cy < my + mode->height) best = m[i];
          }
          if (best) {
            auto* mode = glfwGetVideoMode(best);
            glfwSetWindowMonitor(window, best, 0, 0, mode->width, mode->height, mode->refreshRate);
          }
        } else glfwSetWindowMonitor(window, nullptr, px_, py_, pw, ph, 0);
        glfwSwapInterval(1);
      }
      std::string t = (app.file.empty() ? std::string("Untitled") : app.file.substr(app.file.find_last_of("/\\") + 1)) + (app.unsaved ? "* - " : " - ") + kAppName;
      if (t != title) glfwSetWindowTitle(window, (title = t).c_str());

      ImGui::Render();
      int w, h;
      glfwGetFramebufferSize(window, &w, &h);
      ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
      if (shot && n == frames) saveWindowPng(shot, w, h);
      glfwSwapBuffers(window);
    }
    if (!pngPath.empty()) app.exportPng(pngPath);
    if (!svgPath.empty()) app.exportSvgFile(svgPath);
    if (frames) printf("evaluate %.2f ms, draw %.2f ms, %.0f fps\n", app.graph.evalMs, app.renderer.lastMs, ImGui::GetIO().Framerate);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
  }
  glfwTerminate();
  return 0;
}
