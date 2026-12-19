#pragma once

// The controller interface the chat views talk to. Kept separate from ui.h so
// the controller header can depend on the action contract without pulling in
// the concrete brick/view classes or the document implementation.

#include <mol/paint/geom.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
class ChatStore;
struct Conversation;
struct Message;
}

namespace cx {
class ViewRoot;
}

namespace chatui {
// Commands the views can run. The controller implements this; a view never
// includes the controller, which keeps the tree unit-testable.
struct AppActions {
  virtual ~AppActions() noexcept = default;

  virtual chat::ChatStore &store() noexcept = 0;
  virtual cx::ViewRoot &viewRoot() noexcept = 0;

  virtual void newChat() = 0;
  virtual void selectChat(chat::Conversation *conversation) = 0;
  virtual void deleteChat(chat::Conversation *conversation) = 0;
  // The row's "..." button asks the controller to open its menu at anchor.
  virtual void openChatMenu(chat::Conversation *conversation,
                            cx::Point anchor) = 0;
  virtual void selectModel(stl::StringView model) = 0;

  // The composer's model and reasoning-effort pickers. Implementations that
  // do not offer a picker keep the defaults; the tree still paints both pills.
  virtual void selectReasoningEffort(stl::StringView effort) { (void)effort; }
  virtual stl::StringView reasoningEffort() const noexcept {
    return stl::StringView();
  }
  virtual void openModelMenu(cx::Point anchor) { (void)anchor; }
  virtual void openEffortMenu(cx::Point anchor) { (void)anchor; }
  virtual u32 modelCount() const noexcept { return 0; }
  virtual stl::StringView modelAt(u32 index) const noexcept {
    (void)index;
    return stl::StringView();
  }
  virtual u32 reasoningEffortCount() const noexcept { return 0; }
  virtual stl::StringView reasoningEffortAt(u32 index) const noexcept {
    (void)index;
    return stl::StringView();
  }

  virtual void toggleSettings() = 0;
  virtual void clearChat() = 0;

  // Selection state for the sidebar's painted highlights.
  virtual bool
  isActiveChat(chat::Conversation const *conversation) const noexcept = 0;
  virtual bool isActiveModel(stl::StringView model) const noexcept = 0;

  // The footer's Send button (or Enter in the input) and Stop.
  virtual void submit() = 0;
  virtual void stop() = 0;

  // Message actions: replace a user prompt and resend from it, or discard a
  // completed assistant answer and ask again from the same history.
  virtual bool editMessage(chat::Message *message, stl::StringView text) {
    (void)message;
    (void)text;
    return false;
  }
  virtual bool regenerateMessage(chat::Message *message) {
    (void)message;
    return false;
  }
  virtual bool selectMessageVersion(chat::Message *message) {
    (void)message;
    return false;
  }

  // Applied from the settings pane.
  virtual void applySettings(stl::StringView title,
                             stl::StringView systemPrompt) = 0;
};

} // namespace chatui
