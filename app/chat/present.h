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

#include <std/lib/buffer.h>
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
  cx::ShapedText shape(stl::StringView text, cx::TextStyle style,
                       cx::Glyph *glyphs = nullptr,
                       size_t capacity = 0) const noexcept override;
  bool rasterize(cx::ShapedText const &shaped, cx::Point origin, u8 *mask,
                 i32 width, i32 height, i32 stride) const noexcept override;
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
  stl::Buffer pixels;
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

// Rasterizes the logical list at `scale` (1.0 = straight 1:1 render).
void paint(cx::DrawList const &list, cx::Size logical, cx::f32 scale,
           CanvasBuffer &frame, cx::DrawList &scratch);
} // namespace chatpresent
