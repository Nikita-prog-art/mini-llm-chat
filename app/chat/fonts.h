#pragma once

// Where the app gets its fonts: from the system, never from the repository.
//
// A UI face covers Latin, Cyrillic and Greek but no emoji, an emoji face
// covers emoji but no Cyrillic, and a symbol face covers the arrows and glyph
// icons (send, settings) as line art rather than colour emoji. Markdown answers
// also need bold/italic/monospace faces and a math face for formulae, so the
// app resolves all of them from the system: regular, symbol and emoji faces,
// bold, italic and bold-italic variants of the UI face (Segoe UI / fontconfig
// "sans"), a monospace face and a math face. Missing faces are not an error:
// each one falls back to the faces before it.

#include <std/lib/buffer.h>
#include <std/str/view.h>

namespace chatfonts {
struct FontPaths {
  stl::Buffer primary;
  stl::Buffer symbol;
  stl::Buffer emoji;
  stl::Buffer bold;
  stl::Buffer italic;
  stl::Buffer boldItalic;
  stl::Buffer mono;
  stl::Buffer math;

  bool hasPrimary() const noexcept { return !primary.empty(); }
  bool hasSymbol() const noexcept { return !symbol.empty(); }
  bool hasEmoji() const noexcept { return !emoji.empty(); }
  bool hasBold() const noexcept { return !bold.empty(); }
  bool hasItalic() const noexcept { return !italic.empty(); }
  bool hasBoldItalic() const noexcept { return !boldItalic.empty(); }
  bool hasMono() const noexcept { return !mono.empty(); }
  bool hasMath() const noexcept { return !math.empty(); }

  static stl::StringView pathOf(stl::Buffer const &buffer) noexcept {
    return stl::StringView(static_cast<const u8 *>(buffer.data()),
                           buffer.used());
  }

  stl::StringView primaryPath() const noexcept { return pathOf(primary); }
  stl::StringView symbolPath() const noexcept { return pathOf(symbol); }
  stl::StringView emojiPath() const noexcept { return pathOf(emoji); }
  stl::StringView boldPath() const noexcept { return pathOf(bold); }
  stl::StringView italicPath() const noexcept { return pathOf(italic); }
  stl::StringView boldItalicPath() const noexcept { return pathOf(boldItalic); }
  stl::StringView monoPath() const noexcept { return pathOf(mono); }
  stl::StringView mathPath() const noexcept { return pathOf(math); }
};

// Resolves the eight faces. Environment overrides come first (CX_FONT_PATH /
// CX_DWRITE_FONT for the UI face, CX_SYMBOL_FONT_PATH / CX_SYMBOL_FONT for the
// symbol face, CX_EMOJI_FONT_PATH / CX_DWRITE_EMOJI_FONT for the emoji face,
// and CX_BOLD_FONT_PATH, CX_ITALIC_FONT_PATH, CX_BOLD_ITALIC_FONT_PATH,
// CX_MONO_FONT_PATH, CX_MATH_FONT_PATH / CX_DWRITE_*_FONT for the rest), then
// the platform lookup. A face that resolves to an already chosen file is
// dropped so the chain does not shape the same font twice. Never throws, never
// exits.
FontPaths resolve() noexcept;
} // namespace chatfonts
