#include <app/chat/present.h>

#include <mol/host/headless.h>
#include <mol/paint/damage.h>

#ifdef _WIN32
#include <mol/host/win32.h>
#endif

#include <mol/bricks/theme.h>
#include <mol/paint/draw_list.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
// Records the TextStyle it is asked for, and answers with fixed metrics, so
// a test can see the density scaling without a real font.
struct RecordingBackend : cx::TextBackend {
  mutable cx::f32 lastSize = 0.0f;
  mutable u32 shapeCalls = 0;
  mutable u32 metricsCalls = 0;
  mutable u32 colorCalls = 0;
  mutable cx::Color lastColor{};

  bool match(stl::StringView) const noexcept override { return true; }

  cx::ShapedText shape(stl::StringView, cx::TextStyle style, cx::Glyph *,
                       size_t) const noexcept override {
    lastSize = style.size;
    ++shapeCalls;
    return cx::ShapedText{nullptr, 0, 10.0f, 12.0f, 4.0f, 0, false};
  }

  bool rasterize(cx::ShapedText const &, cx::Point, u8 *, i32, i32,
                 i32) const noexcept override {
    return true;
  }

  bool covers(u32) const noexcept override { return true; }

  bool hasColor() const noexcept override { return true; }

  bool rasterizeColor(cx::ShapedText const &, cx::Point, cx::Color textColor,
                      u8 *rgba, i32 width, i32 height,
                      i32 stride) const noexcept override {
    ++colorCalls;
    lastColor = textColor;

    for (i32 y = 0; y < height; ++y) {
      for (i32 x = 0; x < width * 4; ++x) {
        rgba[y * stride + x] = 0;
      }
    }

    return true;
  }

  cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
    lastSize = style.size;
    ++metricsCalls;
    return cx::TextMetrics{8.0f, 10.0f, 4.0f, 16.0f};
  }
};
// A host that presents into memory, so a presenter test can read every pixel
// and count how many were copied (a damage-limited present must copy only the
// damage rectangles).
struct FrameHost : cx::Host {
  cx::Size logical{100.0f, 50.0f};
  cx::f32 scale = 1.0f;
  stl::Buffer pixels;
  i32 width = 0;
  i32 height = 0;
  u64 copied = 0;

  cx::Size size() const noexcept override { return logical; }

  cx::Size pixelSize() const noexcept override {
    return cx::Size{logical.w * scale, logical.h * scale};
  }

  cx::f32 dpiScale() const noexcept override { return scale; }

  bool poll(cx::Event &) override { return false; }

  bool wait(u64) override { return false; }

  void present(cx::Canvas const &canvas) override {
    ensure(canvas.width, canvas.height);
    copy(canvas,
         cx::Rect{0.0f, 0.0f, (cx::f32)canvas.width, (cx::f32)canvas.height});
  }

  void present(cx::Canvas const &canvas, cx::Damage const &damage) override {
    ensure(canvas.width, canvas.height);

    cx::Rect rects[cx::Damage::maxRects];
    const u32 count =
        cx::pixelDamage(damage, canvas.width, canvas.height, rects);

    for (u32 i = 0; i < count; ++i) {
      copy(canvas, rects[i]);
    }
  }

  cx::Color pixel(i32 x, i32 y) const {
    const u8 *at = static_cast<const u8 *>(pixels.data()) +
                   ((size_t)y * (size_t)width + (size_t)x) * 4u;

    return cx::rgba(at[0], at[1], at[2], at[3]);
  }

private:
  void ensure(i32 w, i32 h) {
    if (w == width && h == height) {
      return;
    }

    width = w;
    height = h;
    pixels.zero((size_t)w * (size_t)h * 4u);
  }

  void copy(cx::Canvas const &canvas, cx::Rect rect) {
    const i32 x0 = (i32)rect.x;
    const i32 y0 = (i32)rect.y;
    const i32 x1 = (i32)rect.right();
    const i32 y1 = (i32)rect.bottom();

    for (i32 y = y0; y < y1; ++y) {
      const u8 *src = canvas.row(y) + (size_t)x0 * 4u;
      u8 *dst = static_cast<u8 *>(pixels.mutData()) +
                ((size_t)y * (size_t)width + (size_t)x0) * 4u;

      for (i32 x = x0; x < x1; ++x) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = src[3];
        src += 4;
        dst += 4;
      }

      copied += (u64)(x1 - x0);
    }
  }
};

const cx::Color testBackground = cx::rgb(10, 20, 30);
const cx::Color testRed = cx::rgb(255, 0, 0);
const cx::Color testGreen = cx::rgb(0, 255, 0);

void paintBase(cx::DrawList &list) {
  list.rect(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f}, testBackground);
  list.rect(cx::Rect{0.0f, 0.0f, 50.0f, 50.0f}, testRed);
}
} // namespace

STD_TEST_SUITE(ChatPresent) {
  STD_TEST(ScaledBackendAsksForPhysicalEm) {
    RecordingBackend inner;
    chatpresent::ScaledTextBackend scaled{&inner, 1.6f};

    const cx::TextMetrics metrics = scaled.metrics(cx::TextStyle{16.0f});

    STD_INSIST(metrics.lineHeight == 16.0f);
    STD_INSIST(inner.lastSize > 25.59f && inner.lastSize < 25.61f);

    scaled.shape(StringView(u8"hello"), cx::TextStyle{16.0f});
    STD_INSIST(inner.lastSize > 25.59f && inner.lastSize < 25.61f);
    STD_INSIST(inner.metricsCalls == 1);
    STD_INSIST(inner.shapeCalls == 1);
  }

  STD_TEST(ScaledBackendForwardsMatchAndRasterize) {
    RecordingBackend inner;
    chatpresent::ScaledTextBackend scaled{&inner, 2.0f};

    STD_INSIST(scaled.match(StringView(u8"DejaVu Sans")));
    STD_INSIST(scaled.rasterize(cx::ShapedText{}, cx::Point{0.0f, 0.0f},
                                nullptr, 0, 0, 0));
  }

  // The presenter scales the display list, not the palette: a color run must
  // reach the inner backend with its text color and its CALLER geometry intact.
  STD_TEST(ScaledBackendForwardsColorRuns) {
    RecordingBackend inner;
    chatpresent::ScaledTextBackend scaled(&inner, 2.0f);

    u8 rgba[8 * 8 * 4] = {};
    const cx::Color textColor = cx::rgb(5, 6, 7);

    STD_INSIST(scaled.hasColor());
    STD_INSIST(scaled.covers(0x1F600u));
    STD_INSIST(scaled.rasterizeColor(cx::ShapedText{}, cx::Point{1, 2},
                                     textColor, rgba, 8, 8, 32));

    STD_INSIST(inner.colorCalls == 1);
    STD_INSIST(inner.lastColor == textColor);
  }

  STD_TEST(ScaleDisplayListMapsEveryCommand) {
    cx::setBricksTextBackend(nullptr);

    cx::DrawList source;

    source.rect(cx::Rect{1.0f, 2.0f, 3.0f, 4.0f}, cx::rgb(255, 0, 0));
    source.round(cx::Rect{5.0f, 6.0f, 7.0f, 8.0f}, 6.0f, cx::rgb(0, 255, 0));
    source.text(cx::Point{9.0f, 10.0f}, StringView(u8"hi"), cx::rgb(0, 0, 255));
    source.clip(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f});
    source.unclip();

    cx::DrawList scaled;

    chatpresent::scaleDisplayList(source, 2.0f, scaled);

    STD_INSIST(scaled.size() == source.size());

    const stl::Vector<cx::DrawCommand> &out = scaled.commands();

    STD_INSIST(out[0].kind == cx::DrawCommandKind::Rect);
    STD_INSIST(out[0].rect.x == 2.0f && out[0].rect.w == 6.0f);
    STD_INSIST(out[1].kind == cx::DrawCommandKind::Round);
    STD_INSIST(out[1].radius == 12.0f);
    STD_INSIST(out[2].kind == cx::DrawCommandKind::Text);
    STD_INSIST(out[2].point.x == 18.0f && out[2].point.y == 20.0f);
    STD_INSIST(out[3].kind == cx::DrawCommandKind::Clip);
    STD_INSIST(out[4].kind == cx::DrawCommandKind::Unclip);
  }

  STD_TEST(CanvasBufferResizesAndClears) {
    chatpresent::CanvasBuffer frame;

    frame.resize(cx::Size{10.0f, 8.0f});
    STD_INSIST(frame.width == 10 && frame.height == 8);
    STD_INSIST(frame.canvas.stride == 40);

    u8 *pixels = frame.canvas.pixels;

    STD_INSIST(pixels != nullptr);

    pixels[0] = 200;

    frame.resize(cx::Size{20.0f, 8.0f});
    STD_INSIST(frame.width == 20);
    STD_INSIST(frame.canvas.pixels[0] == 0);
  }

  STD_TEST(PaintAtOneFillsTheLogicalCanvas) {
    cx::setBricksTextBackend(nullptr);

    cx::DrawList list;

    list.rect(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f}, cx::rgb(255, 0, 0));

    chatpresent::CanvasBuffer frame;
    cx::DrawList scratch;

    chatpresent::paint(list, cx::Size{100.0f, 50.0f}, 1.0f, frame, scratch);

    STD_INSIST(frame.width == 100 && frame.height == 50);
    STD_INSIST(frame.canvas.pixels[0] == 255);
  }

  STD_TEST(PaintAtTwoRendersPhysicalPixels) {
    cx::setBricksTextBackend(nullptr);

    cx::DrawList list;

    // A one-pixel logical square at (1, 1) must cover 2x2 physical pixels
    // when the canvas is rendered at density 2.
    list.rect(cx::Rect{1.0f, 1.0f, 1.0f, 1.0f}, cx::rgb(0, 255, 0));

    chatpresent::CanvasBuffer frame;
    cx::DrawList scratch;

    chatpresent::paint(list, cx::Size{10.0f, 10.0f}, 2.0f, frame, scratch);

    STD_INSIST(frame.width == 20 && frame.height == 20);

    const i32 stride = frame.canvas.stride;
    const u8 *pixels = frame.canvas.pixels;

    const auto at = [pixels, stride](i32 x, i32 y) {
      return pixels[static_cast<size_t>(y) * static_cast<size_t>(stride) +
                    static_cast<size_t>(x) * 4u + 1u];
    };

    STD_INSIST(at(2, 2) == 255);
    STD_INSIST(at(3, 3) == 255);
    STD_INSIST(at(1, 1) == 0);
    STD_INSIST(at(4, 4) == 0);
  }

  STD_TEST(PaintClearsAReusedCanvas) {
    cx::setBricksTextBackend(nullptr);

    chatpresent::CanvasBuffer frame;
    cx::DrawList scratch;
    cx::DrawList red;

    red.rect(cx::Rect{0.0f, 0.0f, 8.0f, 8.0f}, cx::rgb(255, 0, 0));
    chatpresent::paint(red, cx::Size{8.0f, 8.0f}, 1.0f, frame, scratch);
    STD_INSIST(frame.canvas.pixels[0] == 255);

    // An empty frame over the same buffer must not keep the old pixels: the
    // window loop reuses one CanvasBuffer for every frame.
    cx::DrawList empty;

    chatpresent::paint(empty, cx::Size{8.0f, 8.0f}, 1.0f, frame, scratch);
    STD_INSIST(frame.canvas.pixels[0] == 0);
  }

  STD_TEST(DamagePresentKeepsUndamagedPixels) {
    FrameHost host;
    chatpresent::Presenter presenter;

    cx::DrawList base;

    paintBase(base);
    presenter.present(host, base, cx::Damage{});
    STD_INSIST(host.pixel(10, 10) == testRed);
    STD_INSIST(host.pixel(90, 10) == testBackground);

    const u64 before = host.copied;
    cx::DrawList next;

    next.rect(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f}, testBackground);
    next.rect(cx::Rect{0.0f, 0.0f, 50.0f, 50.0f}, testGreen);

    cx::Damage damage;

    damage.add(cx::Rect{0.0f, 0.0f, 50.0f, 50.0f});
    presenter.present(host, next, damage);

    STD_INSIST(host.pixel(10, 10) == testGreen);
    STD_INSIST(host.pixel(90, 10) == testBackground);
    // Only the damaged rectangle reached the host.
    STD_INSIST(host.copied - before == 50u * 50u);
  }

  STD_TEST(DamagePresentErasesTheOldWidget) {
    FrameHost host;
    chatpresent::Presenter presenter;

    cx::DrawList base;

    paintBase(base);
    base.rect(cx::Rect{10.0f, 10.0f, 20.0f, 10.0f}, cx::rgb(255, 255, 255));
    presenter.present(host, base, cx::Damage{});
    STD_INSIST(host.pixel(15, 15) == cx::rgb(255, 255, 255));

    // The new frame has background only there: the damage rectangle must be
    // cleared before rasterizing, or the old white rectangle would remain.
    cx::DrawList next;

    next.rect(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f}, testBackground);

    cx::Damage damage;

    damage.add(cx::Rect{10.0f, 10.0f, 20.0f, 10.0f});
    presenter.present(host, next, damage);

    STD_INSIST(host.pixel(15, 15) == testBackground);
  }

  STD_TEST(InvalidatedPresenterRepaintsEverything) {
    FrameHost host;
    chatpresent::Presenter presenter;

    cx::DrawList base;

    paintBase(base);
    presenter.present(host, base, cx::Damage{});

    const u64 before = host.copied;

    presenter.invalidate();
    presenter.present(host, base, cx::Damage{});

    STD_INSIST(host.copied - before == 100u * 50u);
  }

  STD_TEST(PresenterRepaintsFullyAfterResize) {
    FrameHost host;
    chatpresent::Presenter presenter;

    cx::DrawList base;

    paintBase(base);
    presenter.present(host, base, cx::Damage{});

    host.logical = cx::Size{120.0f, 60.0f};

    cx::DrawList bigger;

    bigger.rect(cx::Rect{0.0f, 0.0f, 120.0f, 60.0f}, testBackground);
    // Empty damage would be a no-op in the damage path; a size change has to
    // fall back to a full frame instead.
    presenter.present(host, bigger, cx::Damage{});

    STD_INSIST(host.width == 120);
    STD_INSIST(host.height == 60);
    STD_INSIST(host.pixel(110, 55) == testBackground);
  }

  STD_TEST(PresenterScalesDamageToPhysicalPixels) {
    FrameHost host;

    host.scale = 2.0f;

    chatpresent::Presenter presenter;

    cx::DrawList base;

    paintBase(base);
    presenter.present(host, base, cx::Damage{});
    STD_INSIST(host.width == 200);
    STD_INSIST(host.pixel(10, 10) == testRed);
    STD_INSIST(host.pixel(150, 10) == testBackground);

    const u64 before = host.copied;
    cx::DrawList next;

    next.rect(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f}, testBackground);
    next.rect(cx::Rect{0.0f, 0.0f, 50.0f, 50.0f}, testGreen);

    cx::Damage damage;

    damage.add(cx::Rect{0.0f, 0.0f, 50.0f, 50.0f});
    presenter.present(host, next, damage);

    STD_INSIST(host.pixel(10, 10) == testGreen);
    STD_INSIST(host.pixel(150, 10) == testBackground);
    // The logical rect is 50x50, so the physical copy is 100x100 pixels.
    STD_INSIST(host.copied - before == 100u * 100u);
  }

#ifdef _WIN32
  // The window path presents through the retained DIB: a damage-limited
  // present must copy exactly the damaged pixels into it and leave the rest of
  // the previous frame intact (DIB kept = the next WM_PAINT is still correct).
  STD_TEST(Win32DamagePresentKeepsTheRestOfTheDib) {
    cx::setBricksTextBackend(nullptr);

    cx::Win32Host host(
        cx::HostConfig{u8"chat-test", cx::Size{64.0f, 32.0f}, 1.0f});

    STD_INSIST(host.available());

    // The client pixel size arrives with WM_SIZE; drain it before presenting.
    cx::Event event;

    while (host.poll(event)) {
    }

    // The window manager may size the client by the display DPI, so the canvas
    // is the host's physical rectangle, not the requested logical one.
    const cx::Size canvasSize = host.pixelSize();

    STD_INSIST(canvasSize.w >= 64.0f);
    STD_INSIST(canvasSize.h >= 32.0f);

    cx::DrawList scratch;
    const auto paintList = [&scratch,
                            canvasSize](cx::DrawList const &list,
                                        chatpresent::CanvasBuffer &frame) {
      chatpresent::paint(list, canvasSize, 1.0f, frame, scratch);
    };

    const cx::Color red = cx::rgb(255, 0, 0);
    const cx::Color blue = cx::rgb(0, 0, 255);
    cx::DrawList redList;

    redList.rect(cx::Rect{0.0f, 0.0f, canvasSize.w, canvasSize.h}, red);

    chatpresent::CanvasBuffer redFrame;

    paintList(redList, redFrame);
    host.present(redFrame.canvas);
    STD_INSIST(host.presentedPixel(2, 2) == red);
    STD_INSIST(host.presentedPixel(60, 30) == red);

    cx::DrawList blueList;

    blueList.rect(cx::Rect{0.0f, 0.0f, 8.0f, 8.0f}, blue);

    chatpresent::CanvasBuffer blueFrame;

    paintList(blueList, blueFrame);

    cx::Damage damage;

    damage.add(cx::Rect{0.0f, 0.0f, 8.0f, 8.0f});
    host.present(blueFrame.canvas, damage);

    STD_INSIST(host.presentedPixel(2, 2) == blue);
    STD_INSIST(host.presentedPixel(60, 30) == red);
    STD_INSIST(host.presentedPixel(20, 2) == red);
  }
#endif

  STD_TEST(PresentationScaleOfAHeadlessHostIsOne) {
    cx::HeadlessHost host(
        cx::HostConfig{u8"chat-test", cx::Size{800.0f, 600.0f}, 1.0f});

    STD_INSIST(chatpresent::presentationScale(host) == 1.0f);

    host.injectResize(cx::Size{800.0f, 600.0f});
  }
}
