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

#include <app/chat/ui.h>
#include <app/chat/fonts.h>
#include <app/chat/present.h>

#include <mol/bricks/text_area.h>
#include <mol/bricks/theme.h>
#include <std/mem/obj_pool.h>
#include <std/thr/coro.h>
#include <std/thr/io_reactor.h>
#include <mol/host/clipboard.h>
#include <mol/host/headless.h>
#include <mol/host/host.h>
#ifdef _WIN32
#include <windows.h>

#include <mol/host/win32.h>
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
#include <mol/text/chain.h>
#include <mol/time/clock.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

#include <stdio.h>
#include <stdlib.h>

namespace {
// Checks that a resolved font path exists without opening/loading the face.
// Optional faces stay lazy: emoji alone is over 12 MiB on Windows and most
// sessions never render an emoji or a formula.
bool fontFileExists(stl::StringView path) noexcept {
  if (path.empty()) {
    return false;
  }

#ifdef _WIN32
  WCHAR wide[1024] = {};

  const int length = MultiByteToWideChar(CP_UTF8, 0,
                                         reinterpret_cast<const char *>(path.data()),
                                         static_cast<int>(path.length()), wide,
                                         1023);

  if (length <= 0) {
    return false;
  }

  wide[length] = L'\0';
  const DWORD attributes = GetFileAttributesW(wide);

  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
  stl::Buffer file(path);
  FILE *stream = fopen(file.cStr(), "rb");

  if (stream == nullptr) {
    return false;
  }

  fclose(stream);
  return true;
#endif
}

// Creates an optional text backend on first use. A chain that has regular
// Latin/Cyrillic text touches only the primary face; emoji, math, mono and
// styled variants are opened only when a run actually asks for them.
class LazyTextBackend final : public cx::TextBackend {
public:
  LazyTextBackend(stl::ObjPool *pool, stl::StringView path) noexcept
      : pool_(pool), path_(path), pathExists_(fontFileExists(path)) {}

  bool valid() const noexcept override { return pathExists_; }

  stl::StringView lastErrorStep() const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr ? backend->lastErrorStep() : stl::StringView();
  }

  bool match(stl::StringView family) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr && backend->match(family);
  }

  bool covers(u32 codepoint) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr && backend->covers(codepoint);
  }

  bool hasColor() const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr && backend->hasColor();
  }

  cx::ShapedText shape(stl::StringView text, cx::TextStyle style,
                       cx::Glyph *glyphs = nullptr,
                       size_t capacity = 0) const noexcept override {
    cx::TextBackend *backend = ensure();

    if (backend == nullptr) {
      return cx::ShapedText{glyphs, 0, 0.0f, 0.0f, 0.0f, 0, false, 0};
    }

    return backend->shape(text, style, glyphs, capacity);
  }

  bool rasterize(cx::ShapedText const &shaped, cx::Point origin, u8 *mask,
                 i32 width, i32 height, i32 stride) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr &&
           backend->rasterize(shaped, origin, mask, width, height, stride);
  }

  bool rasterizeColor(cx::ShapedText const &shaped, cx::Point origin,
                      cx::Color textColor, u8 *rgba, i32 width, i32 height,
                      i32 stride) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr && backend->rasterizeColor(
                                     shaped, origin, textColor, rgba, width,
                                     height, stride);
  }

  cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr ? backend->metrics(style) : cx::stubTextMetrics;
  }

  cx::f32 lineAdvance(stl::StringView text,
                      cx::TextStyle style) const noexcept override {
    cx::TextBackend *backend = ensure();
    return backend != nullptr ? backend->lineAdvance(text, style) : 0.0f;
  }

private:
  cx::TextBackend *ensure() const noexcept {
    if (!attempted_) {
      attempted_ = true;

      if (pathExists_) {
        inner_ = cx::createTextBackend(
            pool_, stl::StringView(
                       static_cast<const u8 *>(path_.data()), path_.used()));
      }
    }

    return inner_ != nullptr && inner_->valid() ? inner_ : nullptr;
  }

  stl::ObjPool *pool_ = nullptr;
  stl::Buffer path_{};
  bool pathExists_ = false;
  mutable cx::TextBackend *inner_ = nullptr;
  mutable bool attempted_ = false;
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

// Debug helper: the commands of one frame, in logical coordinates.
void dumpDrawList(cx::Host &host, cx::DrawList const &list,
                  cx::TextBackend *backend = nullptr) {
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

        if (getenv("CHAT_DEBUG_GLYPHS") != nullptr) {
          cx::Glyph glyphScratch[256];
          cx::StubTextBackend localStub;
          cx::TextBackend &active = backend != nullptr ? *backend : localStub;
          const cx::ShapedText shaped = active.shape(
              command.text, command.style, glyphScratch, 256);

          fprintf(stderr, "    shaped clusters=%zu count=%zu width=%.1f color=%zu\n",
                  shaped.clusters, shaped.count, shaped.width,
                  shaped.colorGlyphs);

          for (size_t g = 0; g < shaped.count; ++g) {
            fprintf(stderr, "      U+%04X x=%.1f adv=%.1f\n",
                    glyphScratch[g].codepoint, glyphScratch[g].x,
                    glyphScratch[g].advance);
          }
        }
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

#endif

// Runs the frame loop's CPU half: build, pump until the requested work
// settles, paint once.
int runHeadless(cx::HeadlessHost &host, chatapp::ChatApp &app, bool demo,
                stl::StringView send, stl::StringView shotPath, bool settings,
                u64 stopMs, cx::f32 density, stl::CoroExecutor *exec) {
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
  // Debug-only counters are loop state, not globals: the loop is the only thing
  // that increments or reads them.
  u64 debugIterations = 0;
  u64 lastDebugPrint = 0;

  while (app.busy() && cx::nowUs() < deadline) {
    // Headless has no window events, but Host::wait() reports a queued event as
    // "ready" and would otherwise spin: drain the queue every pass.
    cx::Event pendingEvent;

    while (host.poll(pendingEvent)) {
    }

    app.sync();

    ++debugIterations;

    if (getenv("CHAT_DEBUG_PUMP") != nullptr) {
      if (cx::nowUs() - lastDebugPrint > 3000000ull) {
        lastDebugPrint = cx::nowUs();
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
      // The request runs as a fiber on this executor: park this fiber so the
      // driver can tick the request, instead of blocking the thread.
      exec->io()->sleep(cx::nowUs() + 2000);
    }
  }

  const bool timedOut = app.busy() && cx::nowUs() >= deadline;

  app.sync();

  app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});
  app.viewRoot().invalidate();
  app.viewRoot().paint(list);
  dumpDrawList(host, list, &app.viewRoot().textBackend());
  chatpresent::paint(list, host.size(), density, frame, scratch,
                     &app.viewRoot().textBackend());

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

  if (timedOut) {
    fprintf(stderr, "chat: headless timed out after 120s\n");
    return 1;
  }
  if (!send.empty() && app.chatRequestFailed()) {
    fprintf(stderr, "chat: headless chat request failed\n");
    return 1;
  }
  return 0;
}

#ifndef _WIN32
bool captureWindow(cx::Host &, stl::StringView) { return false; }
#endif

namespace {
// The window thread owns the executor, so work that arrives while the host is
// blocked in its platform wait has nobody to run it. The host calls this between
// wait slices; it returns true when the loop should come back and paint.
bool tickWhileWaiting(void *context) {
  auto *mainExec = static_cast<stl::MainExecutor *>(context);

  return mainExec != nullptr && mainExec->pollOnce(cx::nowUs());
}
} // namespace

int runInteractive(cx::Host &host, chatapp::ChatApp &app, bool demo,
                   stl::StringView windowShot, u64 windowShotDelayMs,
                   stl::CoroExecutor *exec, stl::MainExecutor *mainExec) {
  cx::DrawList list;
  chatpresent::Presenter presenter;
  const u64 started = cx::nowUs();
  // Debug-only throttle for the status line: loop state, not a global.
  u64 lastStatusPrint = 0;

  app.build();

  if (demo) {
    app.seedDemo();
  }

  app.ui()->arrange(cx::Rect{0.0f, 0.0f, host.size().w, host.size().h});

  // An idle window must not stall the fibers: the host ticks the executor while
  // it waits, and returns from wait when the tick ran something.
  host.setWaitHook(cx::Host::WaitHook{&tickWhileWaiting, mainExec});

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

    app.sync();

    if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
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

        dumpDrawList(host, list, &app.viewRoot().textBackend());

        if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
          fprintf(stderr,
                  "damage: rects=%u bounds=%.0f,%.0f %.0fx%.0f present=%s\n",
                  damage.count(), damage.bounds().x, damage.bounds().y,
                  damage.bounds().w, damage.bounds().h,
                  (presenter.needsFullFrame() || damage.empty()) ? "full"
                                                                 : "damage");
        }

        presenter.present(host, list, damage, &app.viewRoot().textBackend());

        if (!windowShot.empty()) {
          const u64 captureAt =
              started + static_cast<u64>(windowShotDelayMs) * 1000ull;

          if (windowShotDelayMs != 0 && cx::nowUs() < captureAt) {
            // Let the window settle for the requested delay, then paint again
            // and capture; otherwise the shot is written on the first frame.
            app.viewRoot().frame().schedule(captureAt);
            app.viewRoot().invalidate();
            continue;
          }

          const bool wrote = captureWindow(host, windowShot);

          fprintf(stderr, "chat: window shot %s\n",
                  wrote ? "written" : "failed");
          return wrote ? 0 : 1;
        }
      } else {
        app.viewRoot().frame().run();
      }
    } else if (app.busy()) {
      // A request is in flight: park the fiber, not the thread, so the driver
      // keeps ticking the executor and the request fiber makes progress. Window
      // events are drained when this fiber resumes at the deadline.
      exec->io()->sleep(app.viewRoot().frame().nextDeadline());
    } else {
      // Nothing to run: block until an event arrives or the wait hook ran work,
      // so an idle window costs nothing and still does not stall the fibers.
      host.wait(app.viewRoot().frame().nextDeadline());
    }
  }

  return 0;
}
} // namespace

// Everything the app does runs on one fiber of a single-worker executor: the
// thread that owns the window, the GL context and every text backend is the
// executor's worker, and a request can later park on IO without blocking it.
// main() only starts that worker and waits for the app fiber to return.
namespace {
int appMain(int argc, char **argv, stl::ObjPool *pool, stl::CoroExecutor *exec,
            stl::MainExecutor *mainExec) {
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
  bool stateSpecified = false;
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
      stateSpecified = true;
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

  // Demo and headless runs are synthetic unless a state path was named
  // explicitly: never read or overwrite the user's real chats by accident.
  if (!stateSpecified && (headless || demo)) {
    statePath = stl::StringView();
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

  // The presentation context belongs to the root arena, not process-wide
  // state: bricks read it through their attached view.
  const cx::Theme uiTheme = chatui::chatTheme();

  // No font file ships with the app: the typography comes from the system. A
  // single face cannot cover the UI (Latin, Cyrillic), symbols, color emoji,
  // bold/italic/monospace text and math, so the app builds a chain of the
  // system faces it found and lets each text style pick the right one.
  const chatfonts::FontPaths fonts = chatfonts::resolve();

  // Which backend serves a face is the toolkit's decision (DirectWrite on
  // Windows, fontconfig/SDL_ttf elsewhere), so the app names a face and gets a
  // backend: Segoe UI + Segoe UI Symbol + Segoe UI Emoji + Segoe UI variants +
  // Consolas + Cambria Math on Windows, fontconfig's matches on Linux.
  cx::TextBackend *uiFace = cx::createTextBackend(pool, fonts.primaryPath());
  const auto lazyFace = [pool](stl::Buffer const &path) noexcept
      -> cx::TextBackend * {
    return path.empty()
               ? nullptr
               : pool->make<LazyTextBackend>(pool, chatfonts::FontPaths::pathOf(path));
  };

  cx::TextBackend *symbolFace = lazyFace(fonts.symbol);
  cx::TextBackend *emojiFace = lazyFace(fonts.emoji);
  cx::TextBackend *boldFace = lazyFace(fonts.bold);
  cx::TextBackend *italicFace = lazyFace(fonts.italic);
  cx::TextBackend *boldItalicFace = lazyFace(fonts.boldItalic);
  cx::TextBackend *monoFace = lazyFace(fonts.mono);
  cx::TextBackend *mathFace = lazyFace(fonts.math);

  cx::FontChain fontChain;

  if (uiFace->valid()) {
    fontChain.add(uiFace);
  }
  if (symbolFace != nullptr && symbolFace->valid()) {
    fontChain.add(symbolFace);
  }
  if (emojiFace != nullptr && emojiFace->valid()) {
    fontChain.add(emojiFace);
  }
  if (boldFace != nullptr && boldFace->valid()) {
    fontChain.add(boldFace, cx::FontChain::FaceStyle{cx::FontFamily::Default,
                                                     true, false});
  }
  if (italicFace != nullptr && italicFace->valid()) {
    fontChain.add(italicFace, cx::FontChain::FaceStyle{cx::FontFamily::Default,
                                                       false, true});
  }
  if (boldItalicFace != nullptr && boldItalicFace->valid()) {
    fontChain.add(boldItalicFace,
                  cx::FontChain::FaceStyle{cx::FontFamily::Default, true, true});
  }
  if (monoFace != nullptr && monoFace->valid()) {
    fontChain.add(monoFace, cx::FontChain::FaceStyle{cx::FontFamily::Mono,
                                                     false, false});
  }
  if (mathFace != nullptr && mathFace->valid()) {
    fontChain.add(mathFace, cx::FontChain::FaceStyle{cx::FontFamily::Math,
                                                     false, false});
  }

  const stl::StringView why =
      uiFace->lastErrorStep().empty() ? stl::StringView(u8"no font; check fontconfig and CX_FONT_PATH")
                                      : uiFace->lastErrorStep();

  if (getenv("CHAT_DEBUG_DRAW") != nullptr) {
    fprintf(stderr, "fonts: ui=%.*s symbol=%.*s emoji=%.*s\n",
            static_cast<int>(fonts.primaryPath().length()),
            reinterpret_cast<const char *>(fonts.primaryPath().data()),
            static_cast<int>(fonts.symbolPath().length()),
            reinterpret_cast<const char *>(fonts.symbolPath().data()),
            static_cast<int>(fonts.emojiPath().length()),
            reinterpret_cast<const char *>(fonts.emojiPath().data()));
  }

  if (!fontChain.valid()) {
    fprintf(stderr, "chat: no usable system font (%.*s), painting through the stub\n",
            static_cast<int>(why.length()),
            reinterpret_cast<const char *>(why.data()));
  }

  if (headless) {
    cx::Clipboard *appClipboard = pool->make<cx::Clipboard>();
    cx::HeadlessHost host(
        cx::HostConfig{u8"mini-llm-chat", cx::Size{width, height}, 1.0f});
    cx::ViewRoot root(pool);
    root.setClipboard(appClipboard);
    root.setTheme(uiTheme);
    if (fontChain.valid()) {
      root.setTextBackend(&fontChain);
    }
    chatapp::ChatApp app(root, baseUrl, statePath, pool, exec);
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
                       density, exec);
  }

  // The pool owns the window and the app clipboard: it lives exactly as long
  // as the arena, and the app names no platform.
  cx::Clipboard *appClipboard = pool->make<cx::Clipboard>();
  cx::HostConfig hostConfig{u8"mini-llm-chat", cx::Size{width, height}, 1.0f};
  hostConfig.clipboard = appClipboard;
  cx::Host *hostPtr = cx::createHost(pool, hostConfig);

  if (hostPtr == nullptr || !hostPtr->available()) {
    fprintf(stderr,
            "chat: no window (no display); run with --headless instead\n");
    return 2;
  }

  cx::Host &host = *hostPtr;

  host.show();

  cx::ViewRoot root(pool);
  root.setClipboard(appClipboard);
  root.setTheme(uiTheme);
  if (fontChain.valid()) {
    root.setTextBackend(&fontChain);
  }
  chatapp::ChatApp app(root, baseUrl, statePath, pool, exec);

  u64 windowShotDelayMs = 0;

  for (size_t i = 0; i < windowShotDelayText.length(); ++i) {
    const u8 digit = static_cast<const u8 *>(windowShotDelayText.data())[i];

    if (digit < u8'0' || digit > u8'9') {
      break;
    }
    windowShotDelayMs = windowShotDelayMs * 10 + (digit - u8'0');
  }

  return runInteractive(host, app, demo, windowShot, windowShotDelayMs, exec, mainExec);
}
} // namespace

int main(int argc, char **argv) {
  stl::ObjPool::Ref pool = stl::ObjPool::fromMemory();

  // The window, the GL context and every text backend belong to the thread that
  // created them, so the executor runs on this one: main() ticks it and nothing
  // ever resumes a fiber on a foreign thread.
  stl::MainExecutor *mainExec = stl::MainExecutor::create(pool.mutPtr());
  stl::CoroExecutor *exec = mainExec->coro();
  int result = 2;
  bool done = false;

  // A fiber stack from the pool: the app fiber lives until it returns, and its
  // stack dies with the pool. 2 MiB leaves room for the paragraph layout and the
  // raster scratch of the biggest window.
  exec->spawnRun(stl::SpawnParams()
                     .setStack(pool.mutPtr(), 2u << 20)
                     .setRunable([&pool, &result, &done, argc, argv, exec, mainExec] {
                       result = appMain(argc, argv, pool.mutPtr(), exec, mainExec);
                       done = true;
                     }));

  while (!done) {
    mainExec->pollOnce(cx::nowUs() + 16000);
  }

  // The app cancelled its requests on the way out: those fibers still have to
  // reach their end, and they may touch objects that live in this pool. Keep
  // ticking until none is left, then the pool can go.
  exec->join();

  return result;
}
