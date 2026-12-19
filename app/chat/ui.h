#pragma once

// Public view-tree contract for the chat controller and entry point. Concrete
// widgets and brick classes live in ui_impl.h (included only by ui.cpp and the
// view unit tests); callers traffic in these small interfaces and forward
// declarations.

#include <app/chat/actions.h>

#include <mol/paint/geom.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
struct Conversation;
class ChatStore;
}

namespace cx {
class TextArea;
class View;
class ViewRoot;
struct Theme;
}

namespace chatui {
// ---- look -----------------------------------------------------------------
namespace palette {
inline constexpr cx::Color pageBackground = cx::rgb(21, 21, 23);
inline constexpr cx::Color sidebar = cx::rgb(27, 27, 28);
inline constexpr cx::Color surface = cx::rgb(44, 44, 46);
inline constexpr cx::Color elevated = cx::rgb(53, 54, 56);
inline constexpr cx::Color buttonFill = cx::rgb(67, 69, 74);
inline constexpr cx::Color bubble = cx::rgb(44, 44, 46);
inline constexpr cx::Color text = cx::rgb(249, 250, 251);
inline constexpr cx::Color secondary = cx::rgb(207, 211, 214);
inline constexpr cx::Color tertiary = cx::rgb(173, 178, 184);
inline constexpr cx::Color caption = cx::rgb(129, 133, 140);
inline constexpr cx::Color accent = cx::rgb(86, 134, 254);
inline constexpr cx::Color accentHover = cx::rgb(57, 100, 254);
inline constexpr cx::Color brandText = cx::rgb(103, 158, 254);
inline constexpr cx::Color pillFill = cx::rgb(40, 49, 66);
inline constexpr cx::Color pillBorder = cx::rgb(72, 104, 178);
inline constexpr cx::Color divider = cx::rgba(255, 255, 255, 15);
inline constexpr cx::Color ruleLine = cx::rgb(67, 69, 74);
inline constexpr cx::Color error = cx::rgb(242, 90, 90);
} // namespace palette

// The chat look as a value; main installs it on the root context.
cx::Theme chatTheme();

// ---- layout tokens -------------------------------------------------------
inline constexpr cx::f32 sidebarWidth = 261.0f;
inline constexpr cx::f32 headerHeight = 60.0f;
inline constexpr cx::f32 rowGap = 2.0f;
inline constexpr cx::f32 bubblePaddingX = 16.0f;
inline constexpr cx::f32 bubblePaddingY = 10.0f;
inline constexpr cx::f32 messageGap = 18.0f;
inline constexpr cx::f32 columnPadding = 44.0f;
inline constexpr cx::f32 columnMaxWidth = 840.0f;
inline constexpr cx::f32 footerMaxHeight = 160.0f;
inline constexpr cx::f32 composerMaxWidth = 776.0f;
inline constexpr cx::f32 sendButtonSize = 34.0f;
inline constexpr cx::f32 copyButtonWidth = 28.0f;
inline constexpr cx::f32 copyButtonHeight = 28.0f;
inline constexpr cx::f32 versionButtonWidth = 24.0f;
inline constexpr cx::f32 versionLabelWidth = 44.0f;
inline constexpr cx::f32 versionControlGap = 2.0f;
inline constexpr cx::f32 versionControlWidth =
    2.0f * versionButtonWidth + versionLabelWidth +
    2.0f * versionControlGap;
inline constexpr cx::f32 versionActionsGap = 8.0f;
inline constexpr cx::f32 answerCopyGap = 8.0f;
inline constexpr cx::f32 rowButtonHeight = 40.0f;
inline constexpr cx::f32 deleteButtonWidth = 28.0f;
inline constexpr cx::f32 contextMenuWidth = 190.0f;
inline constexpr cx::f32 contextMenuPadding = 6.0f;
inline constexpr cx::f32 contextMenuItemHeight = 30.0f;
inline constexpr u32 contextMenuItemCount = 3;

// The sidebar's public seam: only the controller calls it.
class ChatSidebar {
public:
  virtual ~ChatSidebar() noexcept = default;
  virtual void sync() = 0;
  virtual void setStatus(stl::StringView text) = 0;
};

// The main pane's public seam.
class ChatMain {
public:
  virtual ~ChatMain() noexcept = default;
  virtual void sync(chat::ChatStore &store, bool settingsVisible) = 0;
  virtual void syncLive(chat::ChatStore &store) = 0;
  virtual void setStatus(stl::StringView text, bool error) = 0;
  virtual void setStreaming(bool streaming) = 0;
  virtual void focusInput() = 0;
  virtual cx::TextArea *input() const noexcept = 0;
};

// The window root interface. Concrete widgets are allocated in the root's
// pool by the factory; callers attach the returned view themselves.
class ChatUi {
public:
  static ChatUi *create(cx::ViewRoot &root, AppActions &app);

  virtual ~ChatUi() noexcept = default;
  virtual ChatSidebar *sidebar() const noexcept = 0;
  virtual ChatMain *main() const noexcept = 0;
  virtual cx::View *view() noexcept = 0;
  virtual void arrange(cx::Rect bounds) = 0;
  virtual void openChatMenu(chat::Conversation *conversation,
                            cx::Point anchor) = 0;
  virtual void openModelMenu(cx::Point anchor) = 0;
  virtual void openEffortMenu(cx::Point anchor) = 0;
};
} // namespace chatui
