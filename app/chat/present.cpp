#include <app/chat/present.h>

#include <mol/bricks/theme.h>
#include <mol/paint/damage.h>
#include <mol/raster/raster.h>

#include <std/sys/crt.h>

#include <math.h>

namespace chatpresent {
ScaledTextBackend::ScaledTextBackend(cx::TextBackend const *source,
                                     cx::f32 density)
    : inner_(source), scale_(density > 0.0f ? density : 1.0f) {}

bool ScaledTextBackend::match(stl::StringView family) const noexcept {
  return inner_ != nullptr && inner_->match(family);
}

bool ScaledTextBackend::covers(u32 codepoint) const noexcept {
  return inner_ != nullptr && inner_->covers(codepoint);
}

bool ScaledTextBackend::hasColor() const noexcept {
  return inner_ != nullptr && inner_->hasColor();
}

cx::ShapedText ScaledTextBackend::shape(stl::StringView text,
                                        cx::TextStyle style, cx::Glyph *glyphs,
                                        size_t capacity) const noexcept {
  style.size *= scale_;

  return inner_->shape(text, style, glyphs, capacity);
}

bool ScaledTextBackend::rasterize(cx::ShapedText const &shaped,
                                  cx::Point origin, u8 *mask, i32 width,
                                  i32 height, i32 stride) const noexcept {
  return inner_->rasterize(shaped, origin, mask, width, height, stride);
}

// The color of a run does not depend on the display density: the list scaling
// multiplies coordinates and the style size, not the palette.
bool ScaledTextBackend::rasterizeColor(cx::ShapedText const &shaped,
                                       cx::Point origin, cx::Color textColor,
                                       u8 *rgba, i32 width, i32 height,
                                       i32 stride) const noexcept {
  return inner_->rasterizeColor(shaped, origin, textColor, rgba, width, height,
                                stride);
}

cx::TextMetrics ScaledTextBackend::metrics(cx::TextStyle style) const noexcept {
  style.size *= scale_;

  return inner_->metrics(style);
}

cx::f32 presentationScale(cx::Host const &host) noexcept {
  const cx::Size logical = host.size();
  const cx::Size pixels = host.pixelSize();
  cx::f32 scale = host.dpiScale();

  if (!(scale > 0.0f)) {
    scale = 1.0f;
  }

  if (logical.w > 0.0f && pixels.w > 0.0f && logical.h > 0.0f &&
      pixels.h > 0.0f) {
    const cx::f32 ratioW = pixels.w / logical.w;
    const cx::f32 ratioH = pixels.h / logical.h;
    const cx::f32 ratio = ratioW > ratioH ? ratioW : ratioH;

    if (ratio > 1.0f) {
      scale = ratio;
    }
  }

  return scale;
}

void scaleDisplayList(cx::DrawList const &source, cx::f32 scale,
                      cx::DrawList &out) {
  out.clear();

  const auto scaledRect = [scale](cx::Rect value) noexcept {
    return cx::Rect{value.x * scale, value.y * scale, value.w * scale,
                    value.h * scale};
  };
  const auto scaledPoint = [scale](cx::Point value) noexcept {
    return cx::Point{value.x * scale, value.y * scale};
  };

  for (size_t i = 0; i < source.size(); ++i) {
    const cx::DrawCommand &command = source.commands()[i];

    switch (command.kind) {
    case cx::DrawCommandKind::Rect:
      out.rect(scaledRect(command.rect), command.color);
      break;
    case cx::DrawCommandKind::Round:
      out.round(scaledRect(command.rect), command.radius * scale,
                command.color);
      break;
    case cx::DrawCommandKind::Text:
      // The raster runs through ScaledTextBackend, which scales the em size
      // itself; scaling the style here too would rasterize the run 1/scale too
      // large and clip text that was fitted at the logical size.
      out.text(scaledPoint(command.point), command.text, command.color,
               command.style);
      break;
    case cx::DrawCommandKind::Clip:
      out.clip(scaledRect(command.rect));
      break;
    case cx::DrawCommandKind::Unclip:
      out.unclip();
      break;
    case cx::DrawCommandKind::Image:
      out.image(scaledRect(command.rect), command.image);
      break;
    }
  }
}

void CanvasBuffer::resize(cx::Size size) {
  const i32 w = static_cast<i32>(size.w + 0.5f);
  const i32 h = static_cast<i32>(size.h + 0.5f);

  if (w == width && h == height) {
    return;
  }

  width = w;
  height = h;

  const i32 stride = w > 0 ? w * 4 : 0;
  const size_t bytes =
      static_cast<size_t>(stride) * static_cast<size_t>(h > 0 ? h : 0);

  if (bytes == 0) {
    storage.reset();
    canvas = cx::Canvas{0, 0, 0, nullptr};
    return;
  }

  storage = stl::ObjPool::fromMemory();
  u8 *pixels = static_cast<u8 *>(storage->allocate(bytes));
  stl::memZero(pixels, pixels + bytes);
  canvas = cx::Canvas{w, h, stride, pixels};
}

void CanvasBuffer::clear() {
  const size_t bytes = static_cast<size_t>(width > 0 ? width : 0) *
                       static_cast<size_t>(height > 0 ? height : 0) * 4u;

  if (bytes != 0 && canvas.pixels != nullptr) {
    stl::memZero(canvas.pixels, canvas.pixels + bytes);
  }
}

void Presenter::invalidate() noexcept { full_ = true; }

void Presenter::present(cx::Host &host, cx::DrawList const &list,
                        cx::Damage const &damage, cx::TextBackend *backend) {
  const cx::f32 scale = presentationScale(host);
  const cx::Size logical = host.size();
  // At density 1 the canvas is the logical rectangle; above it the host's
  // physical rectangle is authoritative, so present() stays a 1:1 blit.
  const cx::Size pixels = scale > 1.0f ? host.pixelSize() : logical;
  const i32 width = static_cast<i32>(pixels.w);
  const i32 height = static_cast<i32>(pixels.h);
  const bool resized = width != frame.width || height != frame.height;
  const bool full = full_ || resized || scale != scale_ || damage.empty();

  frame.resize(pixels);

  cx::StubTextBackend localStub;
  cx::TextBackend *active = backend != nullptr ? backend : &localStub;

  if (full) {
    frame.clear();

    if (scale > 1.0f) {
      scaleDisplayList(list, scale, scratch);

      ScaledTextBackend scaled{active, scale};

      cx::rasterize(scratch, frame.canvas, &scaled);
    } else {
      cx::rasterize(list, frame.canvas, active);
    }

    host.present(frame.canvas);
    full_ = false;
    scale_ = scale;

    return;
  }

  cx::Damage physical;

  for (u32 i = 0; i < damage.count(); ++i) {
    const cx::Rect rect = damage.rects()[i];

    physical.add(cx::Rect{rect.x * scale, rect.y * scale, rect.w * scale,
                          rect.h * scale});
  }

  cx::Rect rects[cx::Damage::maxRects];
  const u32 count = cx::pixelDamage(physical, width, height, rects);

  if (count == 0) {
    return;
  }

  for (u32 i = 0; i < count; ++i) {
    const i32 x0 = static_cast<i32>(rects[i].x);
    const i32 y0 = static_cast<i32>(rects[i].y);
    const i32 x1 = static_cast<i32>(rects[i].right());
    const i32 y1 = static_cast<i32>(rects[i].bottom());

    for (i32 y = y0; y < y1; ++y) {
      u8 *row = frame.canvas.pixels +
                static_cast<size_t>(y) * static_cast<size_t>(frame.width) * 4u +
                static_cast<size_t>(x0) * 4u;

      stl::memZero(row, row + static_cast<size_t>(x1 - x0) * 4u);
    }
  }

  if (scale > 1.0f) {
    scaleDisplayList(list, scale, scratch);

    ScaledTextBackend scaled{active, scale};

    cx::rasterize(scratch, frame.canvas, &scaled, physical);
  } else {
    cx::rasterize(list, frame.canvas, active, physical);
  }

  host.present(frame.canvas, physical);
}

void paint(cx::DrawList const &list, cx::Size logical, cx::f32 scale,
           CanvasBuffer &frame, cx::DrawList &scratch,
           cx::TextBackend *backend) {
  cx::StubTextBackend localStub;
  cx::TextBackend *active = backend != nullptr ? backend : &localStub;

  if (!(scale > 1.0f)) {
    frame.resize(logical);
    frame.clear();
    cx::rasterize(list, frame.canvas, active);

    return;
  }

  scaleDisplayList(list, scale, scratch);

  ScaledTextBackend scaled{active, scale};

  frame.resize(cx::Size{logical.w * scale, logical.h * scale});
  frame.clear();
  cx::rasterize(scratch, frame.canvas, &scaled);
}
} // namespace chatpresent
