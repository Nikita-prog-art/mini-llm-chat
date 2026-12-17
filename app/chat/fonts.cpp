#include <app/chat/fonts.h>

#include <std/sys/types.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
    #include <fontconfig/fontconfig.h>
#endif

namespace {
void appendPath(stl::Buffer &out, const char *path) {
  out.reset();

  if (path == nullptr || path[0] == '\0') {
    return;
  }

  out.append(path, strlen(path));
}

void appendEnv(stl::Buffer &out, const char *name) {
  appendPath(out, getenv(name));
}

// Windows: the UI face and the emoji face live in the system font directory.
void appendSystemFont(stl::Buffer &out, const char *file) {
  const char *windir = getenv("WINDIR");

  if (windir == nullptr || windir[0] == '\0') {
    windir = "C:\\Windows";
  }

  char path[512] = {};

  snprintf(path, sizeof(path), "%s\\Fonts\\%s", windir, file);
  appendPath(out, path);
}

#if !defined(_WIN32)
// fontconfig: the first match for `pattern` as a file path.
void appendFcMatch(stl::Buffer &out, const char *pattern) {
  out.reset();

  if (!FcInit()) {
    return;
  }

  FcPattern *query = FcNameParse(reinterpret_cast<const FcChar8 *>(pattern));

  if (query == nullptr) {
    return;
  }

  FcConfigSubstitute(nullptr, query, FcMatchPattern);
  FcDefaultSubstitute(query);

  FcResult result = FcResultNoMatch;
  FcPattern *match = FcFontMatch(nullptr, query, &result);

  FcPatternDestroy(query);

  if (match == nullptr) {
    return;
  }

  FcChar8 *file = nullptr;
  const bool found = FcPatternGetString(match, FC_FILE, 0, &file) ==
                     FcResultMatch &&
                     file != nullptr;

  if (found) {
    out.append(file, strlen(reinterpret_cast<const char *>(file)));
  }

  FcPatternDestroy(match);
}
#endif
} // namespace

namespace chatfonts {
FontPaths resolve() noexcept {
  FontPaths paths;

#ifdef _WIN32
  appendEnv(paths.primary, "CX_DWRITE_FONT");
  appendEnv(paths.symbol, "CX_SYMBOL_FONT");
  appendEnv(paths.emoji, "CX_DWRITE_EMOJI_FONT");
  appendEnv(paths.bold, "CX_DWRITE_BOLD_FONT");
  appendEnv(paths.italic, "CX_DWRITE_ITALIC_FONT");
  appendEnv(paths.boldItalic, "CX_DWRITE_BOLD_ITALIC_FONT");
  appendEnv(paths.mono, "CX_DWRITE_MONO_FONT");
  appendEnv(paths.math, "CX_DWRITE_MATH_FONT");

  if (paths.primary.empty()) {
    appendSystemFont(paths.primary, "segoeui.ttf");
  }
  if (paths.symbol.empty()) {
    appendSystemFont(paths.symbol, "seguisym.ttf");
  }
  if (paths.emoji.empty()) {
    appendSystemFont(paths.emoji, "seguiemj.ttf");
  }
  if (paths.bold.empty()) {
    appendSystemFont(paths.bold, "segoeuib.ttf");
  }
  if (paths.italic.empty()) {
    appendSystemFont(paths.italic, "segoeuii.ttf");
  }
  if (paths.boldItalic.empty()) {
    appendSystemFont(paths.boldItalic, "segoeuiz.ttf");
  }
  if (paths.mono.empty()) {
    appendSystemFont(paths.mono, "consola.ttf");
  }
  if (paths.math.empty()) {
    appendSystemFont(paths.math, "cambria.ttc");
  }
#else
  appendEnv(paths.primary, "CX_FONT_PATH");
  appendEnv(paths.symbol, "CX_SYMBOL_FONT_PATH");
  appendEnv(paths.emoji, "CX_EMOJI_FONT_PATH");
  appendEnv(paths.bold, "CX_BOLD_FONT_PATH");
  appendEnv(paths.italic, "CX_ITALIC_FONT_PATH");
  appendEnv(paths.boldItalic, "CX_BOLD_ITALIC_FONT_PATH");
  appendEnv(paths.mono, "CX_MONO_FONT_PATH");
  appendEnv(paths.math, "CX_MATH_FONT_PATH");

  if (paths.primary.empty()) {
    appendFcMatch(paths.primary, "sans");
  }
  if (paths.symbol.empty()) {
    appendFcMatch(paths.symbol, "sans:charset=2191 2699 25a0");
  }
  if (paths.emoji.empty()) {
    appendFcMatch(paths.emoji, "emoji");
  }
  if (paths.bold.empty()) {
    appendFcMatch(paths.bold, "sans:bold");
  }
  if (paths.italic.empty()) {
    appendFcMatch(paths.italic, "sans:italic");
  }
  if (paths.boldItalic.empty()) {
    appendFcMatch(paths.boldItalic, "sans:bold:italic");
  }
  if (paths.mono.empty()) {
    appendFcMatch(paths.mono, "monospace");
  }
  if (paths.math.empty()) {
    appendFcMatch(paths.math, "math");
  }
#endif

  // A lookup can land on an already chosen face when the system lacks the
  // specialized font; copies of one face would only double the shaping work.
  const auto sameFace = [](stl::Buffer const &a, stl::Buffer const &b) {
    return a.used() == b.used() &&
           memcmp(a.data(), b.data(), a.used()) == 0;
  };

  const auto duplicatesEarlier = [&sameFace](stl::Buffer const &candidate,
                                             stl::Buffer const *const *earlier,
                                             size_t earlierCount) {
    if (candidate.empty()) {
      return false;
    }

    for (size_t i = 0; i < earlierCount; ++i) {
      if (sameFace(candidate, *earlier[i])) {
        return true;
      }
    }

    return false;
  };

  stl::Buffer *all[] = {&paths.primary, &paths.symbol, &paths.emoji,
                        &paths.bold,    &paths.italic, &paths.boldItalic,
                        &paths.mono,    &paths.math};

  for (size_t i = 1; i < sizeof(all) / sizeof(all[0]); ++i) {
    stl::Buffer const *earlier[8];

    for (size_t j = 0; j < i; ++j) {
      earlier[j] = all[j];
    }

    if (duplicatesEarlier(*all[i], earlier, i)) {
      all[i]->reset();
    }
  }

  return paths;
}
} // namespace chatfonts
