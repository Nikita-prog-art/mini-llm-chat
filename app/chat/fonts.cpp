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
  appendEnv(paths.emoji, "CX_DWRITE_EMOJI_FONT");

  if (paths.primary.empty()) {
    appendSystemFont(paths.primary, "segoeui.ttf");
  }
  if (paths.emoji.empty()) {
    appendSystemFont(paths.emoji, "seguiemj.ttf");
  }
#else
  appendEnv(paths.primary, "CX_FONT_PATH");
  appendEnv(paths.emoji, "CX_EMOJI_FONT_PATH");

  if (paths.primary.empty()) {
    appendFcMatch(paths.primary, "sans");
  }
  if (paths.emoji.empty()) {
    appendFcMatch(paths.emoji, "emoji");
  }
#endif

  // The emoji match can land on the UI face when the system has no emoji font;
  // two copies of one face would only double the shaping work.
  if (paths.hasEmoji() &&
      paths.emoji.used() == paths.primary.used() &&
      memcmp(paths.emoji.data(), paths.primary.data(), paths.emoji.used()) == 0) {
    paths.emoji.reset();
  }

  return paths;
}
} // namespace chatfonts
