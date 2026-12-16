#pragma once

// Where the app gets its fonts: from the system, never from the repository.
//
// A UI face covers Latin, Cyrillic and Greek but no emoji, an emoji face
// covers emoji but no Cyrillic, and a symbol face covers the arrows and glyph
// icons (send, settings) as line art rather than colour emoji, so the app
// builds a three-face chain: the system UI font (Segoe UI on Windows, the
// fontconfig "sans" match on Linux), the system symbol font (Segoe UI Symbol
// on Windows, a fontconfig match for the arrow/gear charset on Linux) and the
// system emoji font (Segoe UI Emoji on Windows, fontconfig "emoji"). Missing
// faces are not an error: each one falls back to the faces before it.

#include <std/lib/buffer.h>
#include <std/str/view.h>

namespace chatfonts {
struct FontPaths {
  stl::Buffer primary;
  stl::Buffer symbol;
  stl::Buffer emoji;

  bool hasPrimary() const noexcept { return !primary.empty(); }
  bool hasSymbol() const noexcept { return !symbol.empty(); }
  bool hasEmoji() const noexcept { return !emoji.empty(); }

  stl::StringView primaryPath() const noexcept {
    return stl::StringView(static_cast<const u8 *>(primary.data()),
                           primary.used());
  }

  stl::StringView symbolPath() const noexcept {
    return stl::StringView(static_cast<const u8 *>(symbol.data()),
                           symbol.used());
  }

  stl::StringView emojiPath() const noexcept {
    return stl::StringView(static_cast<const u8 *>(emoji.data()),
                           emoji.used());
  }
};

// Resolves the three faces. Environment overrides come first (CX_FONT_PATH /
// CX_DWRITE_FONT for the UI face, CX_SYMBOL_FONT_PATH / CX_SYMBOL_FONT for the
// symbol face, CX_EMOJI_FONT_PATH / CX_DWRITE_EMOJI_FONT for the emoji face),
// then the platform lookup. Never throws, never exits.
FontPaths resolve() noexcept;
} // namespace chatfonts
