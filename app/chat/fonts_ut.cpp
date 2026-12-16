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

    _putenv_s("CX_DWRITE_FONT", ui);
    _putenv_s("CX_SYMBOL_FONT", symbol);
    _putenv_s("CX_DWRITE_EMOJI_FONT", emoji);
#else
    const char *ui = "/fonts/ui.ttf";
    const char *symbol = "/fonts/symbol.ttf";
    const char *emoji = "/fonts/emoji.ttf";

    setenv("CX_FONT_PATH", ui, 1);
    setenv("CX_SYMBOL_FONT_PATH", symbol, 1);
    setenv("CX_EMOJI_FONT_PATH", emoji, 1);
#endif

    const chatfonts::FontPaths paths = chatfonts::resolve();

    STD_INSIST(paths.hasPrimary());
    STD_INSIST(paths.hasSymbol());
    STD_INSIST(paths.hasEmoji());
    STD_INSIST(paths.primaryPath() ==
               StringView(reinterpret_cast<const u8 *>(ui), strlen(ui)));
    STD_INSIST(paths.symbolPath() ==
               StringView(reinterpret_cast<const u8 *>(symbol), strlen(symbol)));
    STD_INSIST(paths.emojiPath() ==
               StringView(reinterpret_cast<const u8 *>(emoji), strlen(emoji)));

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
