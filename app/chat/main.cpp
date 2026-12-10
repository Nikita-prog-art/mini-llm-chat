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
#include <app/chat/present.h>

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

// Debug helper: the commands of one frame, in logical coordinates.
void dumpDrawList(cx::Host &host, cx::DrawList const &list) {
  const cx::f32 scale = chatpresent::presentationScale(host);

  if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
    fprintf(stderr, "draw: scale=%.3f logical=%.0fx%.0f\n", scale,
            host.size().w, host.size().h);

    for (size_t i = 0; i < list.size(); ++i) {
      const cx::DrawCommand &command = list.commands()[i];

      if (command.kind == cx::DrawCommandKind::Text) {
        fprintf(stderr, "  text x=%.1f y=%.1f clip=%.1f,%.1f %.1fx%.1f: %.*s\n",
                command.point.x, command.point.y, command.clip.x,
                command.clip.y, command.clip.w, command.clip.h,
                static_cast<int>(command.text.length()),
                reinterpret_cast<const char *>(command.text.data()));
      }
    }
  }
}

void presentCpu(cx::Host &host, cx::DrawList const &list,
                chatpresent::CanvasBuffer &frame, cx::DrawList &scratch) {
  // Render at the physical pixel size the window presents at: handing the host
  // a logical canvas makes it stretch the bitmap, and on a 150-160% display
  // that turns every stem into a blurred block ("bold" text, wider-looking
  // glyphs).
  dumpDrawList(host, list);

  chatpresent::paint(list, host.size(), chatpresent::presentationScale(host),
                     frame, scratch);
  host.present(frame.canvas);
}

#ifdef _WIN32
// A GDI readback of the live window: the only way to see what start-up really
// presents, before any resize.
bool captureWindow(cx::Host &host, stl::StringView path) {
  auto *win = dynamic_cast<cx::Win32Host *>(&host);

  if (win == nullptr) {
    return false;
  }

  stl::Buffer rgba;
  cx::Win32Host::Capture capture = win->captureClientArea(rgba, true);

  stl::Buffer pathZ(path);

  pathZ.cStr();

  return cx::Win32Host::writeBmp(stl::StringView(pathZ), capture.canvas);
}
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
                u64 stopMs, cx::f32 density) {
  cx::DrawList list;
  cx::DrawList scratch;
  chatpresent::CanvasBuffer frame;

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
  chatpresent::paint(list, host.size(), density, frame, scratch);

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

#ifndef _WIN32
bool captureWindow(cx::Host &, stl::StringView) { return false; }
#endif

int runInteractive(cx::Host &host, chatapp::ChatApp &app, bool demo,
                   stl::StringView windowShot, u64 windowShotDelayMs) {
  cx::DrawList list;
  chatpresent::Presenter presenter;
  const u64 started = cx::nowUs();

  app.build();

  if (demo) {
    app.seedDemo();
  }

  app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});

  for (;;) {
    cx::Event event;
    bool quit = false;

    size_t drained = 0;

    while (drained < 256 && host.poll(event)) {
      ++drained;

      if (event.type == cx::EventType::Quit) {
        quit = true;
        break;
      }
      if (event.type == cx::EventType::Resize) {
        app.ui()->arrange(cx::Rect{0.0f, 0.0f, event.size.w, event.size.h});
        app.viewRoot().invalidate();
        presenter.invalidate();
        continue;
      }

      app.viewRoot().handle(event);
    }

    if (quit) {
      break;
    }

    app.pump();
    app.sync();

    if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
      static u64 lastStatusPrint = 0;

      if (cx::nowUs() - lastStatusPrint > 2000000ull) {
        lastStatusPrint = cx::nowUs();
        fprintf(stderr, "loop: status=%.*s busy=%d\n",
                static_cast<int>(app.statusText().length()),
                reinterpret_cast<const char *>(app.statusText().data()),
                app.busy() ? 1 : 0);
      }
    }

    host.setCursor(app.viewRoot().cursor());

    if (app.busy()) {
      app.viewRoot().frame().schedule(cx::nowUs() + 16000);
    }

    if (app.viewRoot().frameNeeded()) {
      app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});

      // Snapshot the damage first: invalidate() below adds the whole window to
      // it, so it must be read before. paint() emits only damaged subtrees, so
      // invalidate too: the damage path repaints only the damaged pixels, but
      // every pixel inside them must come from a complete frame (background
      // first, then the widgets).
      const cx::Damage damage = app.viewRoot().damage();

      app.viewRoot().invalidate();
      list.clear();

      if (app.viewRoot().paint(list)) {
        // Consume the accumulated damage (paint() does not clear it): keeping
        // it would make every following frame look like a full-window repaint.
        cx::Damage consumed;

        app.viewRoot().takeDamage(consumed);

        dumpDrawList(host, list);

        if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
          fprintf(stderr,
                  "damage: rects=%u bounds=%.0f,%.0f %.0fx%.0f present=%s\n",
                  damage.count(), damage.bounds().x, damage.bounds().y,
                  damage.bounds().w, damage.bounds().h,
                  (presenter.needsFullFrame() || damage.empty()) ? "full"
                                                                 : "damage");
        }

        presenter.present(host, list, damage);

        if (!windowShot.empty()) {
          const bool wrote = captureWindow(host, windowShot);

          fprintf(stderr, "chat: window shot %s\n",
                  wrote ? "written" : "failed");
          return wrote ? 0 : 1;
        }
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
  stl::StringView densityText;
  stl::StringView windowShot;
  stl::StringView windowShotDelayText;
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
    if (arg.startsWith(stl::StringView(u8"--density="))) {
      densityText =
          arg.suffix(arg.length() - stl::StringView(u8"--density=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--window-shot-delay="))) {
      windowShotDelayText = arg.suffix(
          arg.length() - stl::StringView(u8"--window-shot-delay=").length());
      continue;
    }
    if (arg.startsWith(stl::StringView(u8"--window-shot="))) {
      windowShot = arg.suffix(arg.length() -
                              stl::StringView(u8"--window-shot=").length());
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
             "[--size=WxH] [--density=SCALE]\n");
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

    cx::f32 density = 0.0f;
    cx::f32 fraction = 0.0f;
    cx::f32 divisor = 1.0f;
    bool afterPoint = false;
    const u8 *densityBytes = static_cast<const u8 *>(densityText.data());

    for (size_t i = 0; i < densityText.length(); ++i) {
      const u8 digit = densityBytes[i];

      if (digit == u8'.') {
        afterPoint = true;
        continue;
      }
      if (digit < u8'0' || digit > u8'9') {
        break;
      }
      if (afterPoint) {
        divisor *= 10.0f;
        fraction += static_cast<cx::f32>(digit - u8'0') / divisor;
      } else {
        density = density * 10.0f + static_cast<cx::f32>(digit - u8'0');
      }
    }

    density += fraction;

    if (!(density > 0.0f)) {
      density = 1.0f;
    }

    return runHeadless(host, app, demo, send, shotPath, settings, stopMs,
                       density);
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

  u64 windowShotDelayMs = 0;

  for (size_t i = 0; i < windowShotDelayText.length(); ++i) {
    const u8 digit = static_cast<const u8 *>(windowShotDelayText.data())[i];

    if (digit < u8'0' || digit > u8'9') {
      break;
    }
    windowShotDelayMs = windowShotDelayMs * 10 + (digit - u8'0');
  }

  return runInteractive(host, app, demo, windowShot, windowShotDelayMs);
}
