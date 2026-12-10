#include <app/chat/present.h>

#include <mol/host/headless.h>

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

  cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
    lastSize = style.size;
    ++metricsCalls;
    return cx::TextMetrics{8.0f, 10.0f, 4.0f, 16.0f};
  }
};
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

  STD_TEST(PresentationScaleOfAHeadlessHostIsOne) {
    cx::HeadlessHost host(
        cx::HostConfig{u8"chat-test", cx::Size{800.0f, 600.0f}, 1.0f});

    STD_INSIST(chatpresent::presentationScale(host) == 1.0f);

    host.injectResize(cx::Size{800.0f, 600.0f});
  }
}
