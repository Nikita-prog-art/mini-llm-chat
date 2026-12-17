#pragma once

// A small TeX math typesetter: enough of the formula language an LLM writes to
// set fractions, roots, scripts, big operators with limits, matrices and
// aligned rows. Anything outside the supported subset makes layout() return
// ok=false, and the caller shows the formula source instead.

#include <mol/text/text.h>

#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chattex {
using cx::f32;

// One drawing primitive in formula coordinates: Text is a baseline origin,
// Rect is a top-left corner. Coordinates are relative to the formula's
// baseline (positive y goes down); the color is chosen by the caller.
struct Prim {
  enum class Kind : u8 { Text, Rect };

  Kind kind = Kind::Text;
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 w = 0.0f;
  f32 h = 0.0f;
  cx::TextStyle style{};
  stl::StringView text{};
};

struct Result {
  f32 width = 0.0f;
  f32 ascent = 0.0f;
  f32 descent = 0.0f;
  bool ok = false;
  stl::Vector<Prim> prims{};
};

// Typesets `formula` at `baseSize` pixels. `display` selects display style
// (sums and limits stack their scripts) and zeroes inline compression.
Result layout(stl::StringView formula, f32 baseSize, bool display) noexcept;
} // namespace chattex
