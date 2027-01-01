#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "crash_log.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
// On laptops with two graphics chips, run on the fast one. Spout can only share
// pictures between programs that use the same chip.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
#include <chrono>
#include <thread>

using namespace pp;

static void fail(const char* text) {
#ifdef _WIN32
  MessageBoxA(nullptr, text, kAppName, MB_ICONERROR);
#endif
  fprintf(stderr, "%s\n", text);
}

// Where the time of each frame goes: --timing prints it, leaving out the slow first frames.
struct Timing {
  const char* names[7] = {"animate", "send", "canvas", "nodes", "panels", "interface", "present"};
  double sum[7] = {}, worst = 0, whole = 0, mark = 0, began = 0;
  int frames = 0, seen = 0, kept = 0;
  void begin() {
    double now = glfwGetTime();
    if (seen++ > 30) whole += now - began, worst = std::max(worst, now - began), frames++;
    began = mark = now;
  }
  void lap(int i) {
    double now = glfwGetTime();
    if (seen > 31) sum[i] += now - mark;
    mark = now;
  }
  void print() const {
    if (!frames) return;
    printf("%d frames, %.1f fps, average %.2f ms, slowest %.2f ms\n", frames, frames / whole, whole / frames * 1000, worst * 1000);
    for (int i = 0; i < 7; i++) printf("  %-10s %7.2f ms\n", names[i], sum[i] / frames * 1000);
    fflush(stdout);
  }
};

// One step of everything that is not the interface: listen, animate, send the picture out.
struct Engine {
  App& app;
  bool fixedStep;
  Timing timing;
  double last = glfwGetTime();
  std::vector<float> samples = std::vector<float>(kFftSize);

  void step() {
    double now = glfwGetTime();
    float dt = fixedStep ? 1 / 60.f : (float)std::min(now - last, 0.1);
    last = now;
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
    timing.lap(0);
    app.sendPicture();
    timing.lap(1);
  }
};

#ifdef _WIN32
// Windows stops the main loop while a window is dragged or resized and while a file
// dialog is open. This timer still fires then, so the live output never freezes on stage.
// It is only for those moments: the main loop marks each round in `alive`. And it starts again
// only after a step is done. Otherwise, in a scene where a step takes longer than the timer,
// the next one would always be due already and the main loop would never get its turn back.
static Engine* engine = nullptr;
static double alive = 0;
constexpr UINT kKeepAliveMs = 10;
static void CALLBACK keepAlive(HWND window, UINT, UINT_PTR id, DWORD) {
  double now = glfwGetTime();
  if (!engine || now - alive < 0.1 || now - engine->last < 0.015) return;
  KillTimer(window, id);
  engine->step();
  engine->timing.kept++;
  SetTimer(window, id, kKeepAliveMs, keepAlive);
}
#endif

int main(int argc, char** argv) {
  // Automation flags, used by the tests: --test-beat, --frames N, --shot file.png, --size WxH, --output, --empty, --no-spout, --layout N,
  // --timing (how long each part of a frame takes), --clip file.mp4 (runs 20 s, saves the last 15 and closes),
  // --import drawing.svg
  const char* shot = nullptr;
  int frames = 0, layout = 0, width = 1600, height = 900;
  bool timing = false, testBeat = false, output = false, empty = false, spout = true;
  std::string openPath, pngPath, svgPath, clipPath, wallpaperPath, importPath;
  for (int i = 1; i < argc; i++) {
    auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
    if (!strcmp(argv[i], "--test-beat")) testBeat = true;
    else if (!strcmp(argv[i], "--timing")) timing = true;
    else if (!strcmp(argv[i], "--output")) output = true;
    else if (!strcmp(argv[i], "--empty")) empty = true;
    else if (!strcmp(argv[i], "--no-spout")) spout = false;
    else if (!strcmp(argv[i], "--layout")) layout = atoi(next());
    else if (!strcmp(argv[i], "--frames")) frames = atoi(next());
    else if (!strcmp(argv[i], "--shot")) shot = next();
    else if (!strcmp(argv[i], "--png")) pngPath = next();
    else if (!strcmp(argv[i], "--svg")) svgPath = next();
    else if (!strcmp(argv[i], "--wallpaper")) wallpaperPath = next();
    else if (!strcmp(argv[i], "--import")) importPath = next();
    else if (!strcmp(argv[i], "--clip")) clipPath = next();
    else if (!strcmp(argv[i], "--size")) sscanf(next(), "%dx%d", &width, &height);
    else openPath = argv[i];
  }
  crashlog::start(frames > 0 || !clipPath.empty());
  crashlog::note("%s, built " __DATE__, kAppName);
  glfwSetErrorCallback([](int, const char* m) { crashlog::note("GLFW: %s", m); });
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
    auto glText = [](unsigned name) {
      auto get = (const unsigned char* (*)(unsigned))glfwGetProcAddress("glGetString");
      auto* t = get ? (const char*)get(name) : nullptr;
      return t ? t : "?";
    };
    crashlog::note("graphics: %s, %s, OpenGL %s", glText(0x1F00), glText(0x1F01), glText(0x1F02));
    App app;
    crashlog::note("starting the drawing engine");
    if (!app.renderer.init([](const char* n) { return (void*)glfwGetProcAddress(n); })) return fail(app.renderer.error()), 1;
    crashlog::note("starting the interface");
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard * 0;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    // Remember where the panels are. Automated runs always start from the standard layout.
    static const std::string layoutFile = frames ? "" : layoutPath();
    io.IniFilename = layoutFile.empty() ? nullptr : layoutFile.c_str();
    float sx = 1, sy = 1;
    glfwGetWindowContentScale(window, &sx, &sy);
    ui::applyTheme(std::clamp(sx, 1.f, 4.f));
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 420 core");

    app.newScene(!empty);
    if (!openPath.empty()) app.open(openPath);
    app.outputOnly = output;
    app.spoutOn = spout;
    app.replay.on = !frames;
    app.capture.keepIn(&app.replay.sound);
    if (layout > 0 && layout <= (int)Layout::Count) app.wantLayout = (Layout)(layout - 1);
    crashlog::note("looking for sound sources");
    app.sources = app.capture.sources();
    for (auto& s : app.sources) crashlog::note("  %s", s.name.c_str());
    crashlog::note("starting sound");
    if (testBeat || !app.capture.start(app.sources.front())) {
      std::string why = app.capture.error();
      app.capture.start(app.sources.back());
      if (!testBeat) app.say(why + " Using the test beat instead.");
    }

    crashlog::note("sound: %s", app.capture.current().name.c_str());
    glfwSetWindowUserPointer(window, &app);
    glfwSetDropCallback(window, [](GLFWwindow* w, int n, const char** paths) {
      App& a = *(App*)glfwGetWindowUserPointer(w);
      double x, y;
      glfwGetCursorPos(w, &x, &y);
      a.dropped.assign(paths, paths + n), a.droppedAt = {(float)x, (float)y};
      if (n > 1) a.say("One drawing at a time: only the first file is used.");
    });
    if (!importPath.empty()) app.importArt(importPath);
    Engine eng{app, frames > 0};
#ifdef _WIN32
    engine = &eng;
    if (!frames) SetTimer(glfwGetWin32Window(window), 1, kKeepAliveMs, keepAlive);
#endif
    bool wasOutput = false, f0 = true;
    int px_ = 0, py_ = 0, pw = width, ph = height, n = 0;
    std::string title;
    while (!glfwWindowShouldClose(window) && (!frames || n++ < frames)) {
      bool first = f0;
      f0 = false;
#ifdef _WIN32
      alive = glfwGetTime();
#endif
      eng.timing.begin();
      glfwPollEvents();
      if (first) crashlog::note("first picture: animating and sending");
      eng.step();
      if (first) crashlog::note("first picture: drawing the window");
      if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {  // nothing to draw, but keep sending
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        continue;
      }

      // --- interface ---
      ImGui_ImplOpenGL3_NewFrame();
      ImGui_ImplGlfw_NewFrame();
      ImGui::NewFrame();
      handleShortcuts(app);
      if (app.outputOnly) drawOutputOnly(app);
      else {
        drawMenuBar(app);
        arrangePanels(app);
        drawToolbar(app);
        eng.timing.lap(4);
        drawCanvas(app);
        eng.timing.lap(2);
        drawPalette(app);
        eng.timing.lap(4);
        drawGraph(app);
        eng.timing.lap(3);
        drawProperties(app);
      }
      app.finishImport();
      eng.timing.lap(4);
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
      eng.timing.lap(5);
      glfwSwapBuffers(window);
      eng.timing.lap(6);
      if (first) crashlog::note("running");
      if (static std::string noted; !clipPath.empty() || noted.empty())
        if (std::string e = app.replay.encoder() + app.replay.error(); e != noted) crashlog::note("replay: %s", (noted = e).c_str());
      if (!clipPath.empty()) {
        static bool asked = false;
        if (!asked && app.frame.time > 20) asked = true, app.replay.save(15, clipPath);
        if (asked && !app.replay.saving()) {
          crashlog::note("%s", app.status.c_str());
          break;
        }
      }
    }
    if (!pngPath.empty()) app.exportPng(pngPath);
    if (!svgPath.empty()) app.exportSvgFile(svgPath);
    if (!wallpaperPath.empty() && !app.exportWallpaper(wallpaperPath)) fprintf(stderr, "%s\n", app.status.c_str());
    if (timing) eng.timing.print();
    if (eng.timing.kept) crashlog::note("%d steps while Windows held the main loop", eng.timing.kept);
    if (frames) printf("evaluate %.2f ms, draw %.2f ms, %.0f fps\n", app.graph.evalMs, app.renderer.lastMs, ImGui::GetIO().Framerate);
#ifdef _WIN32
    KillTimer(glfwGetWin32Window(window), 1);
    engine = nullptr;
#endif
    app.spout.stop();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
  }
  glfwTerminate();
  crashlog::note("closed normally");
  return 0;
}
