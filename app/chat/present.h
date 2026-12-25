#pragma once

// Density-aware CPU presentation.
//
// The view tree arranges in logical pixels (Host::size()), but a window
// presents at physical pixels (Host::pixelSize()). A HiDPI display therefore
// exposes two choices: hand the host a logical canvas and let it stretch it
// (nearest neighbour, blocky glyphs), or scale the display list and rasterize
// at the physical size so present is a 1:1 blit.
//
// This module is the second path, shared by the window loop and by the headless
// `--density` gate: `presentationScale()` reads the ratio from the host, and
// `paint()` replays the list scaled and shapes text at `size * scale` through
// ScaledTextBackend.

#include <mol/host/host.h>
#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/text/text.h>

#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chatpresent {
// Wraps the installed backend and asks it for a physical em: the rasterizer
// always passes the logical `TextStyle`, so a backend that honours
// TextStyle::size (SDL_ttf, Pango, DirectWrite) draws glyphs at the density
// the display actually has.
class ScaledTextBackend final : public cx::TextBackend {
public:
  ScaledTextBackend(cx::TextBackend const *source, cx::f32 density);

  bool match(stl::StringView family) const noexcept override;
  bool covers(u32 codepoint) const noexcept override;
  bool hasColor() const noexcept override;
  cx::ShapedText shape(stl::StringView text, cx::TextStyle style,
                       cx::Glyph *glyphs = nullptr,
                       size_t capacity = 0) const noexcept override;
  bool rasterize(cx::ShapedText const &shaped, cx::Point origin, u8 *mask,
                 i32 width, i32 height, i32 stride) const noexcept override;
  bool rasterizeColor(cx::ShapedText const &shaped, cx::Point origin,
                      cx::Color textColor, u8 *rgba, i32 width, i32 height,
                      i32 stride) const noexcept override;
  cx::TextMetrics metrics(cx::TextStyle style) const noexcept override;

private:
  cx::TextBackend const *inner_ = nullptr;
  cx::f32 scale_ = 1.0f;
};

// Physical pixels per logical pixel the host will present at. Uses the
// actual ratio when the window is already sized, and the DPI hint otherwise.
cx::f32 presentationScale(cx::Host const &host) noexcept;

// Replays `source` into `out` with every coordinate multiplied by `scale`.
// Text spans stay borrowed (the caller keeps the bytes alive), clip commands
// are replayed in order so DrawList recomputes their effective intersection.
void scaleDisplayList(cx::DrawList const &source, cx::f32 scale,
                      cx::DrawList &out);

// RGBA8 canvas storage that grows with the requested size and is zeroed on
// resize: the rasterizer writes only covered pixels and blends over zero.
struct CanvasBuffer {
  // The pixel storage is an exact-size allocation from its own small pool,
  // replaced on resize. stl::Buffer would round a 5.9 MiB physical canvas up
  // to an 8 MiB capacity, costing a few MiB of resident memory on HiDPI.
  stl::ObjPool::Ref storage{};
  cx::Canvas canvas{0, 0, 0, nullptr};
  i32 width = 0;
  i32 height = 0;

  void resize(cx::Size size);

  // Clears to transparent black. The rasterizer only writes the pixels it
  // covers, so a reused canvas must be cleared or the previous frame shows
  // through wherever the new one has no command (a stale status text stayed
  // under the new one in the window's transparent header strip).
  void clear();
};

// Rasterizes the logical list at `scale` (1.0 = straight 1:1 render) into a
// freshly cleared canvas: the one-shot path used by the headless gates.
void paint(cx::DrawList const &list, cx::Size logical, cx::f32 scale,
           CanvasBuffer &frame, cx::DrawList &scratch,
           cx::TextBackend *backend = nullptr);

// Persistent damage-preserving presenter for the window loop.
//
// The canvas survives between frames. A frame whose damage covers only a few
// widgets is rasterized with the damage-limited rasterize() and presented with
// Host::present(canvas, damage), so unchanged pixels are neither blended nor
// copied; the first frame, a resize and a density change repaint everything.
// The damaged rectangles are cleared before rasterizing, because the list is
// the complete tree and its top-level background must overwrite the old text.
struct Presenter {
  CanvasBuffer frame;
  cx::DrawList scratch;

  // Next frame repaints the whole canvas (window shown, resized, scale change).
  void invalidate() noexcept;

  // Paints `list` (the complete tree, logical coordinates) and presents it.
  // `damage` is logical, as ViewRoot::damage() reports; empty damage means the
  // frame has no recorded rects and falls back to a full repaint.
  void present(cx::Host &host, cx::DrawList const &list,
               cx::Damage const &damage, cx::TextBackend *backend = nullptr);

  bool needsFullFrame() const noexcept { return full_; }

private:
  bool full_ = true;
  cx::f32 scale_ = 0.0f;
};
} // namespace chatpresent
