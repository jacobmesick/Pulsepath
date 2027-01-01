// Receives one picture from a Spout sender with plain Direct3D 11, as another program would.
// usage: spout_receive <sender name> <out.png> [seconds to wait] [drag|minimize|corner]
// The last argument first puts the program's window in that state, where output must keep moving.
// corner: the scene is tests/corner.pulse, a red box in the top left quarter, and must arrive that way up.
#include <d3d11.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "SpoutSenderNames.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

static int fail(const char* what, HRESULT hr = 0) {
  printf("FAIL: %s (0x%08lx)\n", what, (unsigned long)hr);
  return 1;
}

int main(int argc, char** argv) {
  if (argc < 3) return fail("usage: spout_receive <sender> <out.png> [seconds]");
  int seconds = argc > 3 ? atoi(argv[3]) : 20;
  spoutSenderNames names;
  unsigned w = 0, h = 0;
  HANDLE share = nullptr;
  DWORD format = 0;
  bool found = false;
  for (int i = 0; i < seconds * 10 && !(found = names.GetSenderInfo(argv[1], w, h, share, format)); i++) Sleep(100);
  if (!found) return fail("no sender with that name appeared");
  printf("sender \"%s\" %ux%u, format %lu\n", argv[1], w, h, (unsigned long)format);
  const char* state = argc > 4 ? argv[4] : "";
  bool corner = !strcmp(state, "corner");
  if (*state && !corner) {
    HWND win = FindWindowA("GLFW30", nullptr);
    if (!win) return fail("the program's window was not found");
    PostMessageA(win, WM_SYSCOMMAND, strcmp(state, "drag") ? SC_MINIMIZE : SC_MOVE, 0);
    Sleep(1000);
    GUITHREADINFO gi{sizeof gi};
    GetGUIThreadInfo(GetWindowThreadProcessId(win, nullptr), &gi);
    if (strcmp(state, "drag") ? !IsIconic(win) : !(gi.flags & GUI_INMOVESIZE)) return fail("the window did not go into that state");
  }
  Sleep(1500);  // let a few pictures through

  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  HRESULT hr = E_FAIL;
  for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
    if (SUCCEEDED(hr = D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) break;
  if (!dev) return fail("no Direct3D device", hr);
  ID3D11Texture2D *tex = nullptr, *copy = nullptr;
  if (FAILED(hr = dev->OpenSharedResource(share, __uuidof(ID3D11Texture2D), (void**)&tex))) return fail("could not open the shared picture", hr);
  D3D11_TEXTURE2D_DESC td;
  tex->GetDesc(&td);
  if (td.Width != w || td.Height != h) return fail("the shared picture has another size than announced");
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.MiscFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(hr = dev->CreateTexture2D(&td, nullptr, &copy))) return fail("could not make a readable copy", hr);
  auto grab = [&](std::vector<unsigned char>& px) {
    ctx->CopyResource(copy, tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(hr = ctx->Map(copy, 0, D3D11_MAP_READ, 0, &m))) return false;
    px.resize((size_t)w * h * 4);
    bool bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8X8_UNORM;
    for (unsigned y = 0; y < h; y++)
      for (unsigned x = 0; x < w; x++) {
        auto* s = (unsigned char*)m.pData + y * m.RowPitch + x * 4;
        auto* d = &px[((size_t)y * w + x) * 4];
        d[0] = s[bgra ? 2 : 0], d[1] = s[1], d[2] = s[bgra ? 0 : 2], d[3] = s[3];
      }
    ctx->Unmap(copy, 0);
    return true;
  };
  std::vector<unsigned char> a, b;
  if (!grab(a)) return fail("could not read the picture", hr);
  bool moved = false;
  for (int i = 0; i < 50 && !moved && !corner; i++) Sleep(100), moved = grab(b) && a != b;
  size_t lit = 0;
  for (size_t i = 0; i < a.size(); i += 4) lit += a[i] + a[i + 1] + a[i + 2] > 150;
  FILE* f = fopen(argv[2], "wb");
  if (!f) return fail("could not write the png");
  stbi_write_png_to_func([](void* c, void* d, int n) { fwrite(d, 1, n, (FILE*)c); }, f, (int)w, (int)h, 4, a.data(), (int)w * 4);
  fclose(f);
  printf("bright pixels: %.1f%%, moving: %s\n", 100.0 * lit / (w * (double)h), moved ? "yes" : "no");
  if (!lit) return fail("the picture is empty");
  if (corner) {
    for (int i = 0; i < 4; i++) {
      auto* p = &a[((size_t)(h * (i / 2 ? 3 : 1) / 4) * w + w * (i % 2 ? 3 : 1) / 4) * 4];
      printf("quarter %d: %d %d %d\n", i, p[0], p[1], p[2]);
      if ((p[0] > 240 && p[1] < 10 && p[2] < 10) != (i == 0)) return fail("the picture is flipped or has the wrong colors");
    }
    printf("ok\n");
    return 0;
  }
  if (!moved) return fail("the picture never changes");
  printf("ok\n");
  return 0;
}
