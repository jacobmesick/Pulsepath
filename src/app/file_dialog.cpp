#include "app.h"
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>

namespace pp {
static std::wstring wide(const std::string& s) {
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
  return w;
}
static std::string ask(const char* name, const char* ext, bool save) {
  wchar_t file[2048] = L"";
  std::wstring e = wide(ext), filter = wide(name) + L" (*." + e + L")";
  filter.push_back(0), filter += L"*." + e, filter.push_back(0), filter.push_back(0);
  OPENFILENAMEW o{};
  o.lStructSize = sizeof o;
  o.hwndOwner = GetActiveWindow();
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
std::string askOpenFile(const char* n, const char* e) { return ask(n, e, false); }
std::string askSaveFile(const char* n, const char* e) { return ask(n, e, true); }
}  // namespace pp
#else
namespace pp {  // development builds only: fixed names in the working folder
std::string askOpenFile(const char*, const char* e) { return std::string("scene.") + e; }
std::string askSaveFile(const char*, const char* e) { return std::string("scene.") + e; }
}  // namespace pp
#endif
