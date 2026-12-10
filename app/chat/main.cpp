// mini-llm-chat: the app entry point.
//
// One window with the chat view tree, driven by the same loop app/todo uses:
// poll -> handle -> pump the network -> sync the views -> arrange -> paint ->
// present, and host.wait() until the next frame deadline when nothing is due.
// While a request is in flight the loop schedules a 16 ms wake-up, so streaming
// deltas are pulled without a thread and without blocking the frame.
//
// --headless paints the very same tree into an offscreen canvas (no display, no
// window manager), optionally writes a BMP and can run one real request with
// --send, which makes it a deterministic visual and protocol gate.

#include <app/chat/app.h>

#include <mol/bricks/bricks.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#ifdef _WIN32
#include <windows.h>

#include <mol/host/win32.h>
#include <mol/text/sdl_ttf/embedded_font.h>
#else
#include <mol/host/sdl3.h>
#endif
#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#ifdef _WIN32
#include <mol/text/dwrite/dwrite.h>
#else
#include <mol/text/sdl_ttf/ttf.h>
#endif
#include <mol/time/clock.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

#include <stdio.h>
#include <stdlib.h>

namespace {
// RGBA8 canvas storage that grows with the window, exactly like the todo
// app's software present path. The rasterizer writes only covered pixels, so
// the whole buffer is zeroed on resize.
struct FrameCanvas {
  stl::Buffer pixels;
  cx::Canvas canvas{0, 0, 0, nullptr};
  i32 width = 0;
  i32 height = 0;

  void resize(cx::Size size) {
    const i32 w = static_cast<i32>(size.w);
    const i32 h = static_cast<i32>(size.h);

    if (w == width && h == height) {
      return;
    }

    width = w;
    height = h;
    const i32 stride = w > 0 ? w * 4 : 0;
    const size_t bytes =
        static_cast<size_t>(stride) * static_cast<size_t>(h > 0 ? h : 0);

    if (bytes == 0) {
      canvas = cx::Canvas{0, 0, 0, nullptr};
      return;
    }

    pixels.zero(bytes);
    canvas = cx::Canvas{w, h, stride, static_cast<u8 *>(pixels.mutData())};
  }
};

// Writes the canvas as a bottom-up 24-bit BMP. A deterministic visual check:
// no display, no window manager, no screenshot tool involved.
bool writeBmp(const char *path, cx::Canvas const &canvas) {
  if (canvas.width <= 0 || canvas.height <= 0 || canvas.pixels == nullptr) {
    return false;
  }

  const u32 width = static_cast<u32>(canvas.width);
  const u32 height = static_cast<u32>(canvas.height);
  const u32 rowBytes = width * 3;
  const u32 padding = (4 - (rowBytes % 4)) % 4;
  const u32 imageBytes = (rowBytes + padding) * height;
  const u32 fileBytes = 54 + imageBytes;

  stl::Buffer out;
  u8 header[54]{};

  header[0] = 'B';
  header[1] = 'M';
  header[2] = static_cast<u8>(fileBytes);
  header[3] = static_cast<u8>(fileBytes >> 8);
  header[4] = static_cast<u8>(fileBytes >> 16);
  header[5] = static_cast<u8>(fileBytes >> 24);
  header[10] = 54;
  header[14] = 40;
  header[18] = static_cast<u8>(width);
  header[19] = static_cast<u8>(width >> 8);
  header[20] = static_cast<u8>(width >> 16);
  header[21] = static_cast<u8>(width >> 24);
  header[22] = static_cast<u8>(height);
  header[23] = static_cast<u8>(height >> 8);
  header[24] = static_cast<u8>(height >> 16);
  header[25] = static_cast<u8>(height >> 24);
  header[26] = 1;
  header[28] = 24;

  out.append(header, sizeof(header));

  const u8 zero[3]{};
  for (u32 y = 0; y < height; ++y) {
    const u8 *row = canvas.pixels + static_cast<size_t>(height - 1 - y) *
                                        static_cast<size_t>(canvas.stride);

    for (u32 x = 0; x < width; ++x) {
      const u8 *px = row + static_cast<size_t>(x) * 4;
      const u8 bgr[3]{px[2], px[1], px[0]};

      out.append(bgr, 3);
    }
    if (padding != 0) {
      out.append(zero, padding);
    }
  }

  FILE *file = fopen(path, "wb");

  if (file == nullptr) {
    return false;
  }

  const size_t written = fwrite(out.data(), 1, out.used(), file);

  fclose(file);

  return written == out.used();
}

void presentCpu(cx::Host &host, cx::DrawList const &list, FrameCanvas &frame) {
  frame.resize(host.size());
  cx::rasterize(list, frame.canvas, &cx::bricksTextBackend());
  host.present(frame.canvas);
}

#ifdef _WIN32
namespace {
// DirectWrite loads a font through a file path, and the .exe carries the
// committed TTF inside libmol. Write those bytes to %TEMP% once and use that
// path, so a plain `chat.exe` has real glyphs without CX_DWRITE_FONT.
stl::Buffer stageEmbeddedFont() {
  char tempDir[MAX_PATH] = {};
  const DWORD dirLength = GetTempPathA(MAX_PATH, tempDir);

  if (dirLength == 0 || dirLength >= MAX_PATH) {
    return stl::Buffer();
  }

  stl::Buffer path;

  path.append(tempDir, dirLength);
  path.append("mini-llm-chat-DejaVuSans.ttf",
              sizeof("mini-llm-chat-DejaVuSans.ttf") - 1);
  path.cStr();

  const cx::FontBlob blob = cx::embeddedDejaVuSans();

  if (blob.data == nullptr || blob.size == 0) {
    return stl::Buffer();
  }

  FILE *file = fopen(reinterpret_cast<const char *>(path.data()), "wb");

  if (file == nullptr) {
    return stl::Buffer();
  }

  const size_t written = fwrite(blob.data, 1, blob.size, file);

  if (fclose(file) != 0 || written != blob.size) {
    remove(reinterpret_cast<const char *>(path.data()));
    return stl::Buffer();
  }

  return path;
}
} // namespace
#endif

// Runs the frame loop's CPU half: build, pump until the requested work
// settles, paint once.
int runHeadless(cx::HeadlessHost &host, chatapp::ChatApp &app, bool demo,
                stl::StringView send, stl::StringView shotPath, bool settings,
                u64 stopMs) {
  cx::DrawList list;
  FrameCanvas frame;

  app.build();

  if (demo) {
    app.seedDemo();
  }

  if (settings) {
    app.toggleSettings();
  }

  if (!send.empty()) {
    if (cx::TextArea *input = app.ui()->main()->input(); input != nullptr) {
      input->setValue(send);
    }
    app.submit();
  }

  const u64 started = cx::nowUs();
  const u64 deadline = started + 120000000ull;
  bool stopped = false;

  while (app.busy() && cx::nowUs() < deadline) {
    // Headless has no window events, but Host::wait() reports a queued event as
    // "ready" and would otherwise spin: drain the queue every pass.
    cx::Event pendingEvent;

    while (host.poll(pendingEvent)) {
    }

    app.pump();
    app.sync();

    static u64 debugIterations = 0;
    ++debugIterations;

    if (getenv("CHAT_DEBUG_PUMP") != nullptr) {
      static u64 lastPrint = 0;

      if (cx::nowUs() - lastPrint > 3000000ull) {
        lastPrint = cx::nowUs();
        fprintf(stderr, "pump(%llu): chat=%d models=%d status=%.*s\n",
                static_cast<unsigned long long>(debugIterations),
                app.chatRequestActive() ? 1 : 0,
                app.modelsRequestActive() ? 1 : 0,
                static_cast<int>(app.statusText().length()),
                reinterpret_cast<const char *>(app.statusText().data()));
      }
    }

    if (stopMs != 0 && !stopped && cx::nowUs() - started >= stopMs * 1000ull) {
      app.stop();
      stopped = true;
      continue;
    }

    if (app.busy()) {
      host.wait(cx::nowUs() + 2000);
    }
  }

  app.sync();

  app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});
  app.viewRoot().invalidate();
  app.viewRoot().paint(list);
  frame.resize(host.size());
  cx::rasterize(list, frame.canvas, &cx::bricksTextBackend());

  if (!shotPath.empty()) {
    if (!writeBmp(reinterpret_cast<const char *>(shotPath.data()),
                  frame.canvas)) {
      fprintf(stderr, "chat: cannot write %.*s\n",
              static_cast<int>(shotPath.length()),
              reinterpret_cast<const char *>(shotPath.data()));
      return 1;
    }
    printf("chat: wrote %.*s\n", static_cast<int>(shotPath.length()),
           reinterpret_cast<const char *>(shotPath.data()));
  }

  const chat::ChatStore &store = app.store();
  const chat::Conversation *conversation = store.activeConversation();
  const size_t messages =
      conversation != nullptr ? conversation->messages.length() : 0;

  printf("chat headless ok nodes=%llu commands=%llu messages=%zu model=%.*s "
         "status=%.*s\n",
         static_cast<unsigned long long>(app.viewRoot().drawnNodes()),
         static_cast<unsigned long long>(list.size()), messages,
         static_cast<int>(store.model().length()),
         reinterpret_cast<const char *>(store.model().data()),
         static_cast<int>(app.statusText().length()),
         reinterpret_cast<const char *>(app.statusText().data()));
  return 0;
}

int runInteractive(cx::Host &host, chatapp::ChatApp &app, bool demo) {
  cx::DrawList list;
  FrameCanvas frame;

  app.build();

  if (demo) {
    app.seedDemo();
  }

  app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});

  for (;;) {
    cx::Event event;
    bool quit = false;

    while (host.poll(event)) {
      if (event.type == cx::EventType::Quit) {
        quit = true;
        break;
      }
      if (event.type == cx::EventType::Resize) {
        app.ui()->arrange(cx::Rect{0.0f, 0.0f, event.size.w, event.size.h});
        app.viewRoot().invalidate();
        continue;
      }

      app.viewRoot().handle(event);
    }

    if (quit) {
      break;
    }

    app.pump();
    app.sync();

    host.setCursor(app.viewRoot().cursor());

    if (app.busy()) {
      app.viewRoot().frame().schedule(cx::nowUs() + 16000);
    }

    if (app.viewRoot().frameNeeded()) {
      app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});
      list.clear();

      if (app.viewRoot().paint(list)) {
        presentCpu(host, list, frame);
      } else {
        app.viewRoot().frame().run();
      }
    } else {
      host.wait(app.viewRoot().frame().nextDeadline());
    }
  }

  return 0;
}
} // namespace

int main(int argc, char **argv) {
  stl::StringView shotPath;
  // defaultPath() returns a Buffer by value: binding a StringView to it would
  // dangle as soon as the temporary died, and the app would then save into
  // a path made of freed memory (it did, under the Windows interop).
  stl::Buffer defaultStatePath = chat::ChatStore::defaultPath();
  stl::StringView statePath(defaultStatePath);
  stl::StringView baseUrl(u8"http://127.0.0.1:8787/v1");
  stl::StringView send;
  stl::StringView stopMsText;
  bool headless = false;
  bool demo = false;
  bool settings = false;
  stl::StringView size(u8"1180x800");

  for (int i = 1; i < argc; ++i) {
    const stl::StringView arg(argv[i]);

    if (arg == stl::StringView(u8"--headless")) {
      headless = true;
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--shot="))) {
      shotPath =
          arg.suffix(arg.length() - stl::StringView(u8"--shot=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--state="))) {
      statePath =
          arg.suffix(arg.length() - stl::StringView(u8"--state=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--url="))) {
      baseUrl = arg.suffix(arg.length() - stl::StringView(u8"--url=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--send="))) {
      send = arg.suffix(arg.length() - stl::StringView(u8"--send=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--stop-ms="))) {
      stopMsText =
          arg.suffix(arg.length() - stl::StringView(u8"--stop-ms=").length());
      continue;
    }
    if (arg == stl::StringView(u8"--settings")) {
      settings = true;
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--size="))) {
      size = arg.suffix(arg.length() - stl::StringView(u8"--size=").length());
      continue;
    }
    if (arg == stl::StringView(u8"--demo")) {
      demo = true;
      continue;
    }
    if (arg == stl::StringView(u8"--help")) {
      printf("usage: chat [--headless] [--demo] [--shot=FILE.bmp] "
             "[--state=FILE.json]\n");
      printf("            [--url=http://127.0.0.1:8787/v1] [--send=TEXT] "
             "[--size=WxH]\n");
      return 0;
    }

    fprintf(stderr, "chat: unknown argument %s\n", argv[i]);
    return 2;
  }

  cx::f32 width = 1180.0f;
  cx::f32 height = 800.0f;

  {
    const u8 *data = size.data();
    u32 i = 0;
    u32 value = 0;

    while (i < size.length() && data[i] >= u8'0' && data[i] <= u8'9') {
      value = value * 10 + static_cast<u32>(data[i] - u8'0');
      ++i;
    }
    width = static_cast<cx::f32>(value > 0 ? value : 1180u);

    if (i < size.length() && (data[i] == u8'x' || data[i] == u8'X')) {
      ++i;
      value = 0;

      while (i < size.length() && data[i] >= u8'0' && data[i] <= u8'9') {
        value = value * 10 + static_cast<u32>(data[i] - u8'0');
        ++i;
      }
      height = static_cast<cx::f32>(value > 0 ? value : 800u);
    }
  }

  // The theme and the text backend must be installed before any tree is built:
  // bricks read the theme tokens while constructing.
  cx::setTheme(cx::ThemeKind::Dark);

#ifdef _WIN32
  // Windows has no SDL and no DejaVu family: the DirectWrite backend reads the
  // committed TTF. CX_DWRITE_FONT may point at a Windows-visible copy (win.sh
  // stages one); otherwise the backend falls back to its __FILE__ path, which a
  // Windows process cannot read from a WSL checkout.
  stl::Buffer stagedFont;
  stl::StringView fontPath = cx::DirectWriteTextBackend::defaultFontPath();
  const char *overridePath = getenv("CX_DWRITE_FONT");

  if (overridePath != nullptr && overridePath[0] != '\0') {
    fontPath = stl::StringView(overridePath);
  } else {
    stagedFont = stageEmbeddedFont();

    if (!stagedFont.empty()) {
      stagedFont.cStr();
      fontPath = stl::StringView(stagedFont);
    }
  }

  cx::DirectWriteTextBackend dwrite(fontPath);

  if (dwrite.valid()) {
    cx::setBricksTextBackend(&dwrite);
  } else {
    fprintf(
        stderr,
        "chat: DirectWrite unavailable (%s), painting through the stub\n",
        dwrite.lastErrorStep().empty()
            ? "no font"
            : reinterpret_cast<const char *>(dwrite.lastErrorStep().data()));
  }
#else
  cx::SdlTtfBackend ttf;

  if (ttf.valid()) {
    cx::setBricksTextBackend(&ttf);
  }
#endif

  if (headless) {
    cx::HeadlessHost host(
        cx::HostConfig{u8"mini-llm-chat", cx::Size{width, height}, 1.0f});
    cx::ViewRoot root;
    chatapp::ChatApp app(root, baseUrl, statePath);
    u64 stopMs = 0;

    for (size_t i = 0; i < stopMsText.length(); ++i) {
      const u8 digit = static_cast<const u8 *>(stopMsText.data())[i];

      if (digit < u8'0' || digit > u8'9') {
        break;
      }
      stopMs = stopMs * 10 + static_cast<u64>(digit - u8'0');
    }

    return runHeadless(host, app, demo, send, shotPath, settings, stopMs);
  }

#ifdef _WIN32
  // Win32Host creates its window hidden: an interactive app shows it.
  cx::Win32Host host(
      cx::HostConfig{u8"mini-llm-chat", cx::Size{width, height}, 1.0f});

  if (!host.available()) {
    fprintf(stderr, "chat: cannot create the Win32 window (GetLastError=%lu)\n",
            static_cast<unsigned long>(GetLastError()));
    return 2;
  }
#else
  cx::SDL3Host host(
      cx::HostConfig{u8"mini-llm-chat", cx::Size{width, height}, 1.0f});

  if (!host.available()) {
    fprintf(stderr,
            "chat: no window (no display); run with --headless instead\n");
    return 2;
  }
#endif

  host.show();

  cx::ViewRoot root;
  chatapp::ChatApp app(root, baseUrl, statePath);

  return runInteractive(host, app, demo);
}
