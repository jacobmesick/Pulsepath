#include "crash_log.h"

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>

#include "app.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace pp::crashlog {
static FILE* file = nullptr;
static bool quietRun = false;
static std::string where;

void note(const char* fmt, ...) {
  char line[1024];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  for (FILE* f : {file, quietRun ? stderr : nullptr})
    if (f) fprintf(f, "%s\n", line), fflush(f);
}

#ifdef _WIN32
static void finish(const std::string& reason) {
  static std::atomic<bool> once{false};
  if (once.exchange(true)) return;
  note("STOPPED: %s", reason.c_str());
  if (quietRun) return;
  std::string text = std::string(kAppName) + " had to stop because of an error.\n\nThe details are in\n" + where;
  MessageBoxA(nullptr, text.c_str(), kAppName, MB_ICONERROR | MB_SETFOREGROUND);
}
static std::string place(void* address) {  // module and offset, which can be looked up in the build
  HMODULE m = nullptr;
  char name[MAX_PATH] = "?", out[MAX_PATH + 40];
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)address, &m);
  if (m) GetModuleFileNameA(m, name, MAX_PATH);
  const char* base = strrchr(name, '\\');
  snprintf(out, sizeof out, "%s+0x%llx", base ? base + 1 : name, (unsigned long long)((char*)address - (char*)m));
  return out;
}
static void stack(CONTEXT c) {
  for (int i = 0; i < 32 && c.Rip; i++) {
    note("  at %s", place((void*)c.Rip).c_str());
    DWORD64 base;
    if (auto* fn = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) {
      void* data;
      DWORD64 frame;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fn, &c, &data, &frame, nullptr);
    } else {
      c.Rip = *(DWORD64*)c.Rsp;
      c.Rsp += 8;
    }
  }
}
static LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
  auto* r = e->ExceptionRecord;
  char text[160];
  snprintf(text, sizeof text, "error 0x%08lx in %s, thread %lu", (unsigned long)r->ExceptionCode, place(r->ExceptionAddress).c_str(), GetCurrentThreadId());
  note("%s", text);
  auto* c = e->ContextRecord;
  note("  reading or writing 0x%llx, rax %llx rbx %llx rcx %llx rdx %llx rsi %llx rdi %llx rsp %llx", r->NumberParameters > 1 ? (unsigned long long)r->ExceptionInformation[1] : 0ull,
       c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi, c->Rdi, c->Rsp);
  stack(*e->ContextRecord);
  finish(text);
  TerminateProcess(GetCurrentProcess(), r->ExceptionCode);
  return EXCEPTION_EXECUTE_HANDLER;
}
static void here() {
  CONTEXT c;
  RtlCaptureContext(&c);
  stack(c);
}
#endif

void start(bool quiet) {
  quietRun = quiet;
  std::string layout = layoutPath();
  if (!layout.empty()) {
    auto p = std::filesystem::path(std::u8string(layout.begin(), layout.end())).replace_filename("log.txt");
    auto u = p.u8string();
    where.assign(u.begin(), u.end());
#ifdef _WIN32
    file = _wfopen(p.c_str(), L"w");
#else
    file = fopen(p.c_str(), "w");
#endif
  }
#ifdef _WIN32
  SetUnhandledExceptionFilter(onCrash);
  std::set_terminate([] {
    std::string why = "unhandled error";
    if (auto e = std::current_exception()) try {
        std::rethrow_exception(e);
      } catch (const std::exception& x) {
        why += std::string(": ") + x.what();
      } catch (...) {
      }
    here();
    finish(why);
    TerminateProcess(GetCurrentProcess(), 3);
  });
  signal(SIGABRT, [](int) {
    here();
    finish("the program gave up (abort)");
    TerminateProcess(GetCurrentProcess(), 3);
  });
#endif
}
}  // namespace pp::crashlog
