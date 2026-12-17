#include <app/chat/fonts.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

#include <stdlib.h>
#include <string.h>

using namespace stl;

// The app never ships a font: the paths come from the system, and the
// environment overrides are what tests and packs use to point at a specific
// face. Keep the override contract stable.
STD_TEST_SUITE(ChatFonts) {
  STD_TEST(EnvironmentOverridesWin) {
#ifdef _WIN32
    const char *ui = "C:\\fonts\\ui.ttf";
    const char *symbol = "C:\\fonts\\symbol.ttf";
    const char *emoji = "C:\\fonts\\emoji.ttf";
    const char *bold = "C:\\fonts\\bold.ttf";
    const char *italic = "C:\\fonts\\italic.ttf";
    const char *boldItalic = "C:\\fonts\\bolditalic.ttf";
    const char *mono = "C:\\fonts\\mono.ttf";
    const char *math = "C:\\fonts\\math.ttf";

    _putenv_s("CX_DWRITE_FONT", ui);
    _putenv_s("CX_SYMBOL_FONT", symbol);
    _putenv_s("CX_DWRITE_EMOJI_FONT", emoji);
    _putenv_s("CX_DWRITE_BOLD_FONT", bold);
    _putenv_s("CX_DWRITE_ITALIC_FONT", italic);
    _putenv_s("CX_DWRITE_BOLD_ITALIC_FONT", boldItalic);
    _putenv_s("CX_DWRITE_MONO_FONT", mono);
    _putenv_s("CX_DWRITE_MATH_FONT", math);
#else
    const char *ui = "/fonts/ui.ttf";
    const char *symbol = "/fonts/symbol.ttf";
    const char *emoji = "/fonts/emoji.ttf";
    const char *bold = "/fonts/bold.ttf";
    const char *italic = "/fonts/italic.ttf";
    const char *boldItalic = "/fonts/bolditalic.ttf";
    const char *mono = "/fonts/mono.ttf";
    const char *math = "/fonts/math.ttf";

    setenv("CX_FONT_PATH", ui, 1);
    setenv("CX_SYMBOL_FONT_PATH", symbol, 1);
    setenv("CX_EMOJI_FONT_PATH", emoji, 1);
    setenv("CX_BOLD_FONT_PATH", bold, 1);
    setenv("CX_ITALIC_FONT_PATH", italic, 1);
    setenv("CX_BOLD_ITALIC_FONT_PATH", boldItalic, 1);
    setenv("CX_MONO_FONT_PATH", mono, 1);
    setenv("CX_MATH_FONT_PATH", math, 1);
#endif

    const chatfonts::FontPaths paths = chatfonts::resolve();

    const auto same = [](StringView path, const char *expected) {
      return path == StringView(reinterpret_cast<const u8 *>(expected),
                                strlen(expected));
    };

    STD_INSIST(paths.hasPrimary());
    STD_INSIST(paths.hasSymbol());
    STD_INSIST(paths.hasEmoji());
    STD_INSIST(paths.hasBold());
    STD_INSIST(paths.hasItalic());
    STD_INSIST(paths.hasBoldItalic());
    STD_INSIST(paths.hasMono());
    STD_INSIST(paths.hasMath());
    STD_INSIST(same(paths.primaryPath(), ui));
    STD_INSIST(same(paths.symbolPath(), symbol));
    STD_INSIST(same(paths.emojiPath(), emoji));
    STD_INSIST(same(paths.boldPath(), bold));
    STD_INSIST(same(paths.italicPath(), italic));
    STD_INSIST(same(paths.boldItalicPath(), boldItalic));
    STD_INSIST(same(paths.monoPath(), mono));
    STD_INSIST(same(paths.mathPath(), math));

#ifdef _WIN32
    _putenv_s("CX_DWRITE_FONT", "");
    _putenv_s("CX_SYMBOL_FONT", "");
    _putenv_s("CX_DWRITE_EMOJI_FONT", "");
    _putenv_s("CX_DWRITE_BOLD_FONT", "");
    _putenv_s("CX_DWRITE_ITALIC_FONT", "");
    _putenv_s("CX_DWRITE_BOLD_ITALIC_FONT", "");
    _putenv_s("CX_DWRITE_MONO_FONT", "");
    _putenv_s("CX_DWRITE_MATH_FONT", "");
#else
    unsetenv("CX_FONT_PATH");
    unsetenv("CX_SYMBOL_FONT_PATH");
    unsetenv("CX_EMOJI_FONT_PATH");
    unsetenv("CX_BOLD_FONT_PATH");
    unsetenv("CX_ITALIC_FONT_PATH");
    unsetenv("CX_BOLD_ITALIC_FONT_PATH");
    unsetenv("CX_MONO_FONT_PATH");
    unsetenv("CX_MATH_FONT_PATH");
#endif
  }

  STD_TEST(TheSameFileTwiceIsDroppedAsAnEmojiFace) {
    // A system without an emoji font matches "emoji" to its UI face; two copies
    // of one face would only double the shaping work.
#ifdef _WIN32
    _putenv_s("CX_DWRITE_FONT", "C:\\fonts\\ui.ttf");
    _putenv_s("CX_SYMBOL_FONT", "C:\\fonts\\ui.ttf");
    _putenv_s("CX_DWRITE_EMOJI_FONT", "C:\\fonts\\ui.ttf");
#else
    setenv("CX_FONT_PATH", "/fonts/ui.ttf", 1);
    setenv("CX_SYMBOL_FONT_PATH", "/fonts/ui.ttf", 1);
    setenv("CX_EMOJI_FONT_PATH", "/fonts/ui.ttf", 1);
#endif

    const chatfonts::FontPaths paths = chatfonts::resolve();

    STD_INSIST(paths.hasPrimary());
    STD_INSIST(!paths.hasSymbol());
    STD_INSIST(!paths.hasEmoji());

#ifdef _WIN32
    _putenv_s("CX_DWRITE_FONT", "");
    _putenv_s("CX_SYMBOL_FONT", "");
    _putenv_s("CX_DWRITE_EMOJI_FONT", "");
#else
    unsetenv("CX_FONT_PATH");
    unsetenv("CX_SYMBOL_FONT_PATH");
    unsetenv("CX_EMOJI_FONT_PATH");
#endif
  }
}
