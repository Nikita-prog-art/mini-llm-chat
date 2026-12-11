#include <app/chat/fonts.h>

#include <mol/text/chain.h>

#ifdef _WIN32
#include <mol/text/dwrite/dwrite.h>
#else
#include <mol/text/sdl_ttf/ttf.h>
#endif

#include <std/tst/ut.h>

using namespace stl;

namespace {
// The emoji face of this machine, or nothing when the system has no color emoji
// font: emoji then fall back to the UI face's .notdef, which is not an error.
struct EmojiFace {
#ifdef _WIN32
  cx::DirectWriteTextBackend backend;
#else
  cx::SdlTtfBackend backend;
#endif

  explicit EmojiFace(const chatfonts::FontPaths &paths)
      : backend(paths.emojiPath()) {}
};

cx::ShapedText shapeWith(cx::TextBackend &face, StringView text,
                         cx::Glyph *glyphs, size_t capacity) {
  return face.shape(text, cx::TextStyle{cx::defaultTextStyle().size}, glyphs,
                    capacity);
}
} // namespace

STD_TEST_SUITE(ChatEmoji) {
  // A sequence must not be laid out as its parts: without shaping the advances
  // add up and the run grows to several em, which pushes the rest of the line
  // away. This holds on both fronts even though the composing differs (one glyph
  // on Linux, palette layers on Windows) and Segoe UI Emoji has no flags.
  STD_TEST(SequencesStayWithinACoupleOfEm) {
    const chatfonts::FontPaths paths = chatfonts::resolve();

    if (!paths.hasEmoji()) {
      return;
    }

    EmojiFace face{paths};
    const cx::f32 size = cx::defaultTextStyle().size;

    static cx::Glyph glyphs[64];

    const stl::StringView samples[] = {
        StringView(u8"\xF0\x9F\x87\xB7\xF0\x9F\x87\xBA"),         // flag
        StringView(u8"1\xEF\xB8\x8F\xE2\x83\xA3"),                 // keycap
        StringView(u8"\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"),          // skin tone
        StringView(u8"\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9"), // couple
    };

    for (const stl::StringView &sample : samples) {
      const cx::ShapedText shaped = shapeWith(face.backend, sample, glyphs, 64);

      STD_INSIST(shaped.count > 0);
      STD_INSIST(shaped.width > 0.0f);
      STD_INSIST(shaped.width < size * 2.2f);
    }
  }

#ifndef _WIN32
  // HarfBuzz composes what a cmap lookup cannot: the shape is one glyph whose
  // advance is the sequence's, not the sum of the parts.
  STD_TEST(FlagAndKeycapBecomeOneGlyph) {
    const chatfonts::FontPaths paths = chatfonts::resolve();

    if (!paths.hasEmoji()) {
      return;
    }

    EmojiFace face{paths};
    static cx::Glyph glyphs[16];

    const cx::ShapedText flag = shapeWith(
        face.backend, StringView(u8"\xF0\x9F\x87\xB7\xF0\x9F\x87\xBA"), glyphs, 16);

    STD_INSIST(flag.count == 1);
    STD_INSIST(flag.glyphs[0].glyph != cx::noGlyphId);
    STD_INSIST(flag.glyphs[0].advance > 0.0f);

    const cx::ShapedText keycap =
        shapeWith(face.backend, StringView(u8"1\xEF\xB8\x8F\xE2\x83\xA3"), glyphs, 16);

    STD_INSIST(keycap.count == 1);
    STD_INSIST(keycap.glyphs[0].glyph != cx::noGlyphId);
  }

  // Plain text must not go through HarfBuzz: its advances are the FreeType
  // per-code-point ones, which every other layout decision already assumes.
  STD_TEST(PlainTextKeepsOneGlyphPerCodePoint) {
    const chatfonts::FontPaths paths = chatfonts::resolve();
    EmojiFace face{paths};

    static cx::Glyph glyphs[16];
    const cx::ShapedText shaped =
        shapeWith(face.backend, StringView(u8"\xD0\xB6\xD0\xB8"), glyphs, 16);

    STD_INSIST(shaped.count == 2);
    STD_INSIST(shaped.glyphs[0].glyph == cx::noGlyphId);
  }
#endif
}
