#include <app/chat/present.h>

#include <mol/bricks/theme.h>
#include <mol/raster/raster.h>

#include <math.h>

namespace chatpresent {
ScaledTextBackend::ScaledTextBackend(cx::TextBackend const *source,
                                     cx::f32 density)
    : inner_(source), scale_(density > 0.0f ? density : 1.0f) {}

bool ScaledTextBackend::match(stl::StringView family) const noexcept {
  return inner_ != nullptr && inner_->match(family);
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
      out.text(scaledPoint(command.point), command.text, command.color);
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
    canvas = cx::Canvas{0, 0, 0, nullptr};
    return;
  }

  pixels.zero(bytes);
  canvas = cx::Canvas{w, h, stride, static_cast<u8 *>(pixels.mutData())};
}

void CanvasBuffer::clear() {
  const size_t bytes =
      static_cast<size_t>(width > 0 ? width : 0) *
      static_cast<size_t>(height > 0 ? height : 0) * 4u;

  if (bytes != 0) {
    pixels.zero(bytes);
  }
}

void paint(cx::DrawList const &list, cx::Size logical, cx::f32 scale,
           CanvasBuffer &frame, cx::DrawList &scratch) {
  cx::TextBackend *backend = &cx::bricksTextBackend();

  if (!(scale > 1.0f)) {
    frame.resize(logical);
    frame.clear();
    cx::rasterize(list, frame.canvas, backend);

    return;
  }

  scaleDisplayList(list, scale, scratch);

  ScaledTextBackend scaled{backend, scale};

  frame.resize(cx::Size{logical.w * scale, logical.h * scale});
  frame.clear();
  cx::rasterize(scratch, frame.canvas, &scaled);
}
} // namespace chatpresent
