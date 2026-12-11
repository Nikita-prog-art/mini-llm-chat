#pragma once

// The chat window's view tree: a sidebar of conversations and models next to a
// main pane with a header, the scrolling transcript and the input footer.
//
// Every view here is a plain cxmol View (some compose bricks: Button, Label,
// Paragraph, TextArea, Scroll). The tree never talks to the network and never
// owns data: it reads the ChatStore through the AppActions interface and asks
// the controller to run a command, exactly like a generated `.view.tree`
// component binds its peers. The controller rebuilds the sidebar when the
// store's structural revision changes and refreshes only the live message while
// a response streams.

#include <app/chat/store.h>

#include <mol/bricks/bricks.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chatui {
// ---- layout tokens -------------------------------------------------------
inline constexpr cx::f32 sidebarWidth = 264.0f;
inline constexpr cx::f32 headerHeight = 44.0f;
inline constexpr cx::f32 rowGap = 6.0f;
inline constexpr cx::f32 bubblePadding = 10.0f;
inline constexpr cx::f32 bubbleGap = 4.0f;
inline constexpr cx::f32 messageGap = 10.0f;
inline constexpr cx::f32 columnPadding = 14.0f;
inline constexpr cx::f32 footerMaxHeight = 160.0f;
inline constexpr cx::f32 sendButtonWidth = 96.0f;
inline constexpr cx::f32 rowButtonHeight = 34.0f;
inline constexpr cx::f32 deleteButtonWidth = 34.0f;

// Commands the views can run. The controller implements this; a view never
// includes the controller, which keeps the tree unit-testable.
struct AppActions {
  virtual ~AppActions() noexcept = default;

  virtual chat::ChatStore &store() noexcept = 0;
  virtual cx::ViewRoot &viewRoot() noexcept = 0;

  virtual void newChat() = 0;
  virtual void selectChat(chat::Conversation *conversation) = 0;
  virtual void deleteChat(chat::Conversation *conversation) = 0;
  virtual void selectModel(stl::StringView model) = 0;

  virtual void toggleSettings() = 0;
  virtual void clearChat() = 0;

  // Selection state for the sidebar's painted highlights.
  virtual bool
  isActiveChat(chat::Conversation const *conversation) const noexcept = 0;
  virtual bool isActiveModel(stl::StringView model) const noexcept = 0;

  // The footer's Send button (or Enter in the input) and Stop.
  virtual void submit() = 0;
  virtual void stop() = 0;

  // Applied from the settings pane.
  virtual void applySettings(stl::StringView title,
                             stl::StringView systemPrompt) = 0;
};

// ---- small button subclasses (their click action is bound in the ctor) ---

class NewChatButton : public cx::Button {
public:
  explicit NewChatButton(AppActions *app);

private:
  void click();

  AppActions *app_ = nullptr;
};

class ChatButton : public cx::Button {
public:
  ChatButton(AppActions *app, chat::Conversation *conversation);

  chat::Conversation *conversation() const noexcept;

  void paint(cx::DrawList &out) const override;

private:
  void click();

  AppActions *app_ = nullptr;
  chat::Conversation *conversation_ = nullptr;
  // The label points at this: the button is built before it is attached to a
  // root, so it cannot intern, and it lives as long as the text it shows.
  stl::Buffer label_{};
};

class DeleteChatButton : public cx::Button {
public:
  DeleteChatButton(AppActions *app, chat::Conversation *conversation);

private:
  void click();

  AppActions *app_ = nullptr;
  chat::Conversation *conversation_ = nullptr;
};

class ModelButton : public cx::Button {
public:
  ModelButton(AppActions *app, stl::StringView model);

  void paint(cx::DrawList &out) const override;

private:
  void click();

  AppActions *app_ = nullptr;
  stl::Buffer model_{};
};

// One sidebar row: a title button that takes the free width and a delete
// button on its right.
class ChatRow : public cx::View {
public:
  ChatRow() noexcept;
  ~ChatRow() override;

  void build(cx::ViewRoot &root, AppActions *app,
             chat::Conversation *conversation);

  ChatButton *titleButton() const noexcept;
  DeleteChatButton *deleteButton() const noexcept;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  ChatButton *title_ = nullptr;
  DeleteChatButton *remove_ = nullptr;
  cx::f32 height_ = rowButtonHeight;
};

// The vertical sidebar: "New chat", the conversation list, a "Models"
// section and the settings entry. It is a Scroll, so a long list scrolls with
// the wheel; its children are rebuilt from the store on a structural change.
class Sidebar : public cx::Scroll {
public:
  Sidebar() noexcept;
  ~Sidebar() override;

  void build(cx::ViewRoot &root, AppActions *app);

  // Rebuilds the children from the store and the current model list.
  void sync();

  // Replaces the model list shown under "Models".
  void setModels(stl::StringView const *models, size_t count);

  void setStatus(stl::StringView text);

  // Text a label points at is interned in the tree's pool, because the label
  // holds a view and sync() builds the text on the spot.
  stl::StringView interned(stl::StringView text) const;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  void clearChildren();
  void appendRow(cx::View *row);

  AppActions *app_ = nullptr;
  cx::ViewRoot *root_ = nullptr;
  stl::ObjPool::Ref modelsPool_;
  stl::Vector<stl::StringView> models_{};
  size_t modelsShown_ = 0;
  stl::Buffer status_{};
  u64 syncedRevision_ = 0;
};

// One message bubble. Assistant answers paint their reasoning paragraph muted
// above the answer; user messages are tinted and inset from the left.
class MessageView : public cx::View {
public:
  MessageView() noexcept;
  ~MessageView() override;

  void build(cx::ViewRoot &root, chat::Message *message);

  chat::Message *message() const noexcept;

  // Copies the message's current text into the paragraphs (streaming).
  void refresh();

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;
  void paint(cx::DrawList &out) const override;

private:
  cx::Rect bubbleRect(cx::Rect content) const;
  cx::f32 innerWidth(cx::Rect content) const;

  chat::Message *message_ = nullptr;
  cx::Paragraph *text_ = nullptr;
  cx::Paragraph *reasoning_ = nullptr;
  cx::Label *who_ = nullptr;
  bool user_ = false;
  bool hasReasoning_ = false;
  cx::Rect bubble_{};
};

// The transcript: a Scroll that stacks message views and keeps itself pinned
// to the bottom while the user has not scrolled away.
class MessageList : public cx::Scroll {
public:
  MessageList() noexcept;
  ~MessageList() override;

  void build(cx::ViewRoot &root);

  // Rebuilds every bubble for the active conversation of `store`.
  void sync(chat::ChatStore &store);

  // Copies the text of the message being streamed into its live bubble.
  void updateLive(stl::StringView text, stl::StringView reasoning);

  void scrollToBottom();

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;
  void paint(cx::DrawList &out) const override;

private:
  void clearChildren();

  cx::ViewRoot *root_ = nullptr;
  MessageView *live_ = nullptr;
  bool stickToBottom_ = true;
  cx::f32 contentHeight_ = 0.0f;
};

class SettingsPane : public cx::View {
public:
  SettingsPane() noexcept;
  ~SettingsPane() override;

  void build(cx::ViewRoot &root, AppActions *app, chat::ChatStore &store);

  // Reloads the fields from the store (opening the pane).
  void reload(chat::ChatStore &store);

  cx::TextArea *systemPromptField() const noexcept;
  cx::String *titleField() const noexcept;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  void apply();
  void close();

  AppActions *app_ = nullptr;
  cx::Label *heading_ = nullptr;
  cx::Label *titleCaption_ = nullptr;
  cx::String *title_ = nullptr;
  cx::Label *promptCaption_ = nullptr;
  cx::TextArea *prompt_ = nullptr;
  cx::Button *apply_ = nullptr;
  cx::Button *back_ = nullptr;
};

// The main pane: header with the chat title, the model and the two toggles;
// the transcript (or the settings pane); the input footer.
class MainPane : public cx::View {
public:
  MainPane() noexcept;
  ~MainPane() override;

  void build(cx::ViewRoot &root, AppActions *app);

  MessageList *messages() const noexcept;
  cx::TextArea *input() const noexcept;
  cx::Button *sendButton() const noexcept;
  SettingsPane *settings() const noexcept;

  // Updates the header and toggles settings/transcript.
  void sync(chat::ChatStore &store, bool settingsVisible);
  void syncLive(chat::ChatStore &store);

  void setStatus(stl::StringView text, bool error);
  void setStreaming(bool streaming);
  void focusInput();
  void submitInput();

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  void submit();
  // The label holds a view, so text built during a frame is interned in the
  // tree's pool before it is handed over.
  stl::StringView interned(stl::StringView text) const;
  void applyHeaderText();

  AppActions *app_ = nullptr;
  cx::ViewRoot *root_ = nullptr;

  cx::Label *title_ = nullptr;
  cx::Label *model_ = nullptr;
  cx::Label *status_ = nullptr;
  stl::Buffer titleText_{};
  stl::Buffer modelText_{};
  stl::Buffer statusText_{};
  cx::f32 titleWidth_ = 0.0f;
  cx::f32 modelWidth_ = 0.0f;
  cx::f32 statusWidth_ = 0.0f;
  cx::Button *settingsButton_ = nullptr;
  cx::Button *clearButton_ = nullptr;

  MessageList *messages_ = nullptr;
  SettingsPane *settings_ = nullptr;
  bool settingsVisible_ = false;

  cx::TextArea *input_ = nullptr;
  cx::Button *send_ = nullptr;
  bool streaming_ = false;
  cx::f32 footerHeight_ = 48.0f;
};

// The window root: sidebar on the left, main pane on the right.
class ChatRoot : public cx::View {
public:
  ChatRoot() noexcept;
  ~ChatRoot() override;

  void build(cx::ViewRoot &root, AppActions *app);

  Sidebar *sidebar() const noexcept;
  MainPane *main() const noexcept;

  void paint(cx::DrawList &out) const override;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  Sidebar *sidebar_ = nullptr;
  MainPane *main_ = nullptr;
};
} // namespace chatui
