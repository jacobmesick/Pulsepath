#include "app.h"
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

#include <filesystem>
#include <fstream>
#include <thread>

namespace pp {
static std::wstring wide(const std::string& s) {
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
  return w;
}
// Windows' dialogs need a thread set up for them. The sound and video parts may have set up the main thread
// another way already, and then a folder dialog never appears. This one keeps the program's window alive meanwhile.
template <class F> static std::string onDialogThread(F&& show) {
  std::string out;
  HWND owner = GetActiveWindow();
  HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread t([&] {
    const bool started = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    out = show(owner);
    if (started) CoUninitialize();
    SetEvent(done);
  });
  while (MsgWaitForMultipleObjects(1, &done, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) TranslateMessage(&m), DispatchMessageW(&m);
  t.join();
  CloseHandle(done);
  if (owner) SetForegroundWindow(owner);
  return out;
}
static std::string ask(HWND owner, const char* name, const char* ext, bool save) {
  wchar_t file[2048] = L"";
  std::wstring e = wide(ext), all;  // "svg;ai" offers both
  for (size_t i = 0; i <= e.size();) {
    size_t k = std::min(e.find(L';', i), e.size());
    all += (all.empty() ? L"*." : L";*.") + e.substr(i, k - i);
    i = k + 1;
  }
  e = e.substr(0, e.find(L';'));
  std::wstring filter = wide(name) + L" (" + all + L")";
  filter.push_back(0), filter += all, filter.push_back(0), filter.push_back(0);
  OPENFILENAMEW o{};
  o.lStructSize = sizeof o;
  o.hwndOwner = owner;
  o.lpstrFilter = filter.c_str();
  o.lpstrFile = file;
  o.nMaxFile = 2048;
  o.lpstrDefExt = e.c_str();
  o.Flags = OFN_NOCHANGEDIR | OFN_EXPLORER | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  if (!(save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o))) return "";
  std::string out(WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr), 0);
  WideCharToMultiByte(CP_UTF8, 0, file, -1, out.data(), (int)out.size(), nullptr, nullptr);
  out.resize(out.size() - 1);
  return out;
}
static std::string narrow(const std::wstring& w) {
  std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0);
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
  return s;
}
static std::string folder(HWND owner, const char* title) {
  std::string out;
  IFileOpenDialog* d = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
    FILEOPENDIALOGOPTIONS o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    d->SetTitle(wide(title).c_str());
    IShellItem* item = nullptr;
    wchar_t* path = nullptr;
    if (SUCCEEDED(d->Show(owner)) && SUCCEEDED(d->GetResult(&item))) {
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out = narrow(path), CoTaskMemFree(path);
      item->Release();
    }
    d->Release();
  }
  return out;
}
std::string askFolder(const char* title) { return onDialogThread([&](HWND w) { return folder(w, title); }); }
std::string wallpaperProjects() {
  namespace fs = std::filesystem;
  wchar_t steam[1024];
  DWORD size = sizeof steam;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, steam, &size) != ERROR_SUCCESS) return "";
  std::vector<fs::path> libraries{steam};
  // Steam lists its other drives in a text file, as "path" "D:\\SteamLibrary".
  std::ifstream list(libraries[0] / "steamapps" / "libraryfolders.vdf");
  for (std::string line; std::getline(list, line);) {
    size_t k = line.find("\"path\"");
    if (k == std::string::npos || (k = line.find('"', k + 6)) == std::string::npos) continue;
    std::string p;
    for (size_t i = k + 1; i < line.size() && line[i] != '"'; i++) {
      if (line[i] == '\\' && i + 1 < line.size()) i++;
      p += line[i];
    }
    libraries.push_back(wide(p));
  }
  std::error_code e;
  for (auto& l : libraries) {
    fs::path we = l / "steamapps" / "common" / "wallpaper_engine";
    if (fs::is_directory(we / "projects", e)) return narrow((we / "projects" / "myprojects").wstring());
  }
  return "";
}
std::string askOpenFile(const char* n, const char* e) { return onDialogThread([&](HWND w) { return ask(w, n, e, false); }); }
std::string askSaveFile(const char* n, const char* e) { return onDialogThread([&](HWND w) { return ask(w, n, e, true); }); }
}  // namespace pp
#else
namespace pp {  // development builds only: fixed names in the working folder
std::string askOpenFile(const char*, const char* e) { std::string x = e; return "scene." + x.substr(0, x.find(';')); }
std::string askSaveFile(const char*, const char* e) { return std::string("scene.") + e; }
std::string askFolder(const char*) { return "."; }
std::string wallpaperProjects() { return ""; }
}  // namespace pp
#endif
