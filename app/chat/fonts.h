#pragma once

// Where the app gets its fonts: from the system, never from the repository.
//
// A UI face covers Latin, Cyrillic and Greek but no emoji, and an emoji face
// covers emoji but no Cyrillic, so the app builds a two-face chain: the system
// UI font (Segoe UI on Windows, the fontconfig "sans" match on Linux) and the
// system emoji font (Segoe UI Emoji on Windows, fontconfig "emoji"). Missing
// emoji font is not an error: the chain falls back to the UI face only.

#include <std/lib/buffer.h>
#include <std/str/view.h>

namespace chatfonts {
struct FontPaths {
  stl::Buffer primary;
  stl::Buffer emoji;

  bool hasPrimary() const noexcept { return !primary.empty(); }
  bool hasEmoji() const noexcept { return !emoji.empty(); }

  stl::StringView primaryPath() const noexcept {
    return stl::StringView(static_cast<const u8 *>(primary.data()),
                           primary.used());
  }

  stl::StringView emojiPath() const noexcept {
    return stl::StringView(static_cast<const u8 *>(emoji.data()),
                           emoji.used());
  }
};

// Resolves the two faces. Environment overrides come first (CX_FONT_PATH /
// CX_DWRITE_FONT for the UI face, CX_EMOJI_FONT_PATH / CX_DWRITE_EMOJI_FONT for
// the emoji face), then the platform lookup. Never throws, never exits.
FontPaths resolve() noexcept;
} // namespace chatfonts
