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
// ---- look -----------------------------------------------------------------
//
// The window follows the DeepSeek chat demo: a near-black page, a slightly
// lighter sidebar, quiet 14px rows and one blue accent for the brand, the
// active model and the send button. Values are typed here because the brick
// theme is process-wide; installChatTheme() hands the same tokens to the brick
// widgets so a Label or a TextArea in the settings pane matches by itself.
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

// Installs the chat look as the process-wide brick theme.
void installChatTheme();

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

// ---- small button subclasses (their click action is bound in the ctor) ---

class NewChatButton : public cx::Button {
public:
  explicit NewChatButton(AppActions *app);

  void paint(cx::DrawList &out) const override;
  cx::Size measureContent(cx::Constraints constraints) const override;

private:
  void click();

  AppActions *app_ = nullptr;
};

class ChatButton : public cx::Button {
public:
  ChatButton(AppActions *app, chat::Conversation *conversation);

  void setConversation(chat::Conversation *conversation);
  chat::Conversation *conversation() const noexcept;

  void paint(cx::DrawList &out) const override;
  cx::Size measureContent(cx::Constraints constraints) const override;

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

  void setConversation(chat::Conversation *conversation);
  void paint(cx::DrawList &out) const override;
  cx::Size measureContent(cx::Constraints constraints) const override;

private:
  void click();

  AppActions *app_ = nullptr;
  chat::Conversation *conversation_ = nullptr;
};

class ModelButton : public cx::Button {
public:
  ModelButton(AppActions *app, stl::StringView model);

  void setModel(stl::StringView model);
  void paint(cx::DrawList &out) const override;
  cx::Size measureContent(cx::Constraints constraints) const override;

private:
  void click();

  AppActions *app_ = nullptr;
  stl::Buffer model_{};
};

class SettingsButton : public cx::Button {
public:
  explicit SettingsButton(AppActions *app);

  void paint(cx::DrawList &out) const override;
  cx::Size measureContent(cx::Constraints constraints) const override;

private:
  void click();

  AppActions *app_ = nullptr;
};

// A small caption above a section ("Today", "Models") and the footer note.
// Label paints at the theme size; these are a step smaller, like the demo.
class CaptionLabel : public cx::Label {
public:
  explicit CaptionLabel(cx::f32 size = 12.0f);

  void setTone(cx::Color color);
  void setInset(cx::f32 insetX);

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;

private:
  cx::f32 size_;
  cx::f32 insetX_ = 0.0f;
  cx::Color tone_{};
  bool customTone_ = false;
};

// The "Thought" header of an assistant message: a flat button spanning the
// column that toggles the reasoning block. The blue dot, label and chevron are
// painted here, so the whole header (not just the glyph) is the click target;
// Button supplies focus, keyboard activation and the click action.
class ThoughtButton : public cx::Button {
public:
  ThoughtButton() noexcept;

  void setCollapsed(bool collapsed);

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;

private:
  bool collapsed_ = false;
};

// The small "Copy" action under a completed assistant answer. It copies the
// raw Markdown answer, not just the visible selection.
class CopyAnswerButton : public cx::Button {
public:
  CopyAnswerButton() noexcept;

  // Shows the check icon for a second and schedules the repaint that restores
  // the copy icon, mirroring the demo's CopyButton.
  void markCopied();
  bool copied() const noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;

private:
  u64 copiedUntilUs_ = 0;
};

// The small "Edit" action under a user prompt.
class EditButton : public cx::Button {
public:
  EditButton() noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;
};

// The small "Regenerate" action under a completed assistant answer.
class RegenerateButton : public cx::Button {
public:
  RegenerateButton() noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;
};

// The previous/next arrows of the version switcher under a message.
class VersionNavButton : public cx::Button {
public:
  explicit VersionNavButton(bool next) noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;

private:
  bool next_ = false;
};

// A picker chip in the composer: the active model or the reasoning effort.
// It is a Button so clicking opens the corresponding menu; `setText` keeps
// the same persistent-buffer lifetime rule as the composer's label fitting.
class ModelPill : public cx::Button {
public:
  ModelPill() noexcept;

  void setText(stl::StringView text);
  stl::StringView Text() const noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;
};

using ReasoningPill = ModelPill;

// A quiet action: the surface tone and a hairline border instead of the blue
// primary fill, for Back and Clear chat next to the primary Save.
class SecondaryButton : public cx::Button {
public:
  SecondaryButton() noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;
};

// The round send button: an up arrow at rest, a square while a response is
// streaming. Label() stays "Send"/"Stop", which is what the app and the a11y
// name talk about.
class SendButton : public cx::Button {
public:
  SendButton() noexcept;

  cx::Size measureContent(cx::Constraints constraints) const override;
  void paint(cx::DrawList &out) const override;
};

// One sidebar row: a title button that takes the free width and a delete
// button on its right.
class ChatRow : public cx::View {
public:
  ChatRow() noexcept;
  ~ChatRow() override;

  void build(cx::ViewRoot &root, AppActions *app,
             chat::Conversation *conversation);

  // Reuses a built row for another conversation.
  void bind(cx::ViewRoot &root, AppActions *app,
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

// The vertical sidebar: the blue brand line, the "New chat" pill, the
// scrollable conversation list, and the settings entry pinned to the bottom.
// The list rebuilds on a structural change. Model selection now lives in the
// composer, so the old "Models" section is gone.
class Sidebar : public cx::View {
public:
  Sidebar() noexcept;
  ~Sidebar() override;

  void build(cx::ViewRoot &root, AppActions *app);

  // Rebuilds the conversation list from the store.
  void sync();

  // Legacy no-op kept for callers from before the composer picker; the
  // sidebar no longer owns a model list.
  void setModels(stl::StringView const *models, size_t count);

  void setStatus(stl::StringView text);

  cx::Button *newChatButton() const noexcept;
  ChatRow *chatRow(size_t index) const noexcept;
  ModelButton *modelButton(size_t index) const noexcept;
  cx::Button *settingsButton() const noexcept;

  void paint(cx::DrawList &out) const override;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  AppActions *app_ = nullptr;
  cx::ViewRoot *root_ = nullptr;
  cx::Scroll *list_ = nullptr;
  cx::Button *newChat_ = nullptr;
  cx::Button *settings_ = nullptr;
  stl::Vector<ChatRow *> rows_{};
  stl::Vector<ChatRow *> spareRows_{};
  CaptionLabel *historyCaption_ = nullptr;
  stl::Buffer status_{};
  u64 syncedRevision_ = 0;
};

class MessageList;

// One message: the user's words in a right-aligned rounded bubble, the
// assistant's answer as plain page text with a muted "Thought" block above it.
class MessageView : public cx::View {
public:
  MessageView() noexcept;
  ~MessageView() override;

  void build(cx::ViewRoot &root, chat::Message *message);

  // Reuses a built bubble for another message instead of allocating a fresh
  // view tree on every structural sync.
  void bind(cx::ViewRoot &root, chat::Message *message);

  chat::Message *message() const noexcept;

  // Copies the message's current text into the paragraphs (streaming).
  void refresh();

  // Marks the answer text as a completed assistant answer and renders its
  // markdown/TeX instead of the raw source.
  void setMarkdown(bool markdown);

  // The header toggle of the reasoning block, or null before build().
  cx::Button *reasoningToggle() const noexcept;
  bool reasoningCollapsed() const noexcept;

  // The enclosing transcript, told to hold its offset for the arrange caused by
  // a collapsible block opening/closing.
  void setScrollOwner(cx::Scroll *scroll) noexcept;

  // The controller whose message actions the buttons invoke; MainPane wires
  // this through MessageList.
  void setApp(AppActions *app) noexcept;
  void setBusy(bool busy);

  // Sibling versions under the same parent; shown as "< 1 / 2 >".
  void setVersions(u32 index, u32 count, chat::Message *previous,
                   chat::Message *next);

  cx::Paragraph *textView() const noexcept { return text_; }
  cx::Paragraph *reasoningView() const noexcept { return reasoning_; }
  cx::MarkdownView *markdownView() const noexcept { return markdownView_; }
  cx::Button *copyButton() const noexcept { return copy_; }
  bool copyButtonVisible() const noexcept {
    return showCopy_ && copy_ != nullptr;
  }
  cx::Button *editButton() const noexcept { return edit_; }
  bool editButtonVisible() const noexcept {
    return showEdit_ && edit_ != nullptr;
  }
  cx::Button *regenerateButton() const noexcept { return regenerate_; }
  bool regenerateButtonVisible() const noexcept {
    return showRegenerate_ && regenerate_ != nullptr;
  }
  cx::TextArea *editor() const noexcept { return editor_; }
  cx::Button *cancelEditButton() const noexcept { return cancelEdit_; }
  cx::Button *saveEditButton() const noexcept { return saveEdit_; }
  bool isEditing() const noexcept { return editing_; }
  void cancelEditing() { cancelEdit(); }
  cx::Button *previousVersionButton() const noexcept {
    return previousVersionButton_;
  }
  cx::Button *nextVersionButton() const noexcept {
    return nextVersionButton_;
  }
  CaptionLabel *versionLabel() const noexcept { return versionLabel_; }
  bool versionSwitcherVisible() const noexcept { return showVersions_; }
  stl::StringView versionCountText() const noexcept {
    return stl::StringView(versionText_);
  }

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;
  void paint(cx::DrawList &out) const override;

private:
  friend class MessageList;

  cx::f32 bubbleWidthFor(cx::f32 width) const;
  cx::f32 editorHeightFor(cx::f32 width) const;
  void toggleReasoning();
  void copyAnswer();
  void beginEdit();
  void cancelEdit();
  void submitEdit();
  void regenerate();
  void selectPreviousVersion();
  void selectNextVersion();

  chat::Message *message_ = nullptr;
  cx::Paragraph *text_ = nullptr;
  cx::Paragraph *reasoning_ = nullptr;
  cx::MarkdownView *markdownView_ = nullptr;
  ThoughtButton *thought_ = nullptr;
  CopyAnswerButton *copy_ = nullptr;
  EditButton *edit_ = nullptr;
  RegenerateButton *regenerate_ = nullptr;
  cx::TextArea *editor_ = nullptr;
  cx::Button *cancelEdit_ = nullptr;
  cx::Button *saveEdit_ = nullptr;
  VersionNavButton *previousVersionButton_ = nullptr;
  VersionNavButton *nextVersionButton_ = nullptr;
  CaptionLabel *versionLabel_ = nullptr;
  chat::Message *previousVersion_ = nullptr;
  chat::Message *nextVersion_ = nullptr;
  stl::Buffer versionText_{};
  AppActions *app_ = nullptr;
  cx::Scroll *scrollOwner_ = nullptr;
  bool reasoningCollapsed_ = false;
  bool user_ = false;
  bool hasReasoning_ = false;
  bool system_ = false;
  bool markdown_ = false;
  bool rich_ = false;
  bool editing_ = false;
  bool busy_ = false;
  cx::Rect bubble_{};
  cx::Rect thoughtRect_{};
  cx::Rect reasoningRect_{};
  cx::Rect copyRect_{};
  cx::Rect editRect_{};
  cx::Rect regenerateRect_{};
  cx::Rect previousVersionRect_{};
  cx::Rect nextVersionRect_{};
  cx::Rect versionLabelRect_{};
  cx::Rect editorCard_{};
  u32 versionIndex_ = 0;
  u32 versionTotal_ = 1;
  bool showCopy_ = false;
  bool showEdit_ = false;
  bool showRegenerate_ = false;
  bool showVersions_ = false;
  // Arranged content origin: paint() translates the stored rectangles by the
  // ancestor scroll offset (bounds() carries it, the stored rects do not).
  cx::Point origin_{};
};

// A read-only text view that can take part in the transcript selection: either
// a Paragraph (raw/plain text) or a MarkdownView (rendered markdown + TeX).
struct SelectableTextTarget {
  cx::View *view = nullptr;
  cx::Paragraph *paragraph = nullptr;
  cx::MarkdownView *markdown = nullptr;

  u32 length() const;
  u32 hit(cx::Point windowPoint) const;
  void wordRangeAt(cx::Point windowPoint, u32 &start, u32 &end) const;
  void paragraphRangeAt(cx::Point windowPoint, u32 &start, u32 &end) const;
  bool hasSelection() const;
  void setSelection(u32 start, u32 end) const;
  void clearSelection() const;
  void appendSelectedText(stl::Buffer &out) const;
};

// The transcript: a Scroll that stacks message views and keeps itself pinned
// to the bottom while the user has not scrolled away. It also owns the
// cross-message text selection: drag with the left button, Ctrl+C copies the
// visible text, Ctrl+A selects everything, Escape clears.
class MessageList : public cx::Scroll {
public:
  MessageList() noexcept;
  ~MessageList() override;

  void build(cx::ViewRoot &root);
  void setApp(AppActions *app) noexcept;

  // Rebuilds every bubble for the active conversation of `store`.
  void sync(chat::ChatStore &store);

  // Copies the text of the message being streamed into its live bubble.
  void updateLive(stl::StringView text, stl::StringView reasoning);

  // While streaming, the last assistant bubble stays raw; when streaming ends
  // it is re-rendered as markdown/TeX.
  void setStreaming(bool streaming);

  bool hasSelection() const noexcept;
  bool selectionDragging() const noexcept;

  // Used by the context menu and tests; the keyboard shortcuts call the same
  // operations.
  void copySelection();
  void selectAllText();
  bool clearSelection();

  // Mouse moves/ups are forwarded from ChatRoot when a drag leaves the
  // transcript viewport, so releasing outside still ends the selection.
  bool handleSelectionDrag(cx::Event const &event);

  bool onEvent(cx::Event const &event) override;
  bool onKeyDown(cx::Event const &event) override;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeChildren(cx::Rect content) override;
  void paint(cx::DrawList &out) const override;

private:
  void collectSelectable(stl::Vector<SelectableTextTarget> &out) const;
  bool selectionMouseDown(cx::Event const &event);
  bool selectionMouseMove(cx::Event const &event);
  bool selectionMouseUp(cx::Event const &event);
  bool updateSelectionFocus(cx::Point point);
  bool selectionPointTarget(cx::Point point, cx::View *&view,
                            u32 &offset) const;
  void extendSelectionFromBase(cx::Point point);
  bool hasSelectionState() const noexcept;

  void applySelection();
  bool selectionTouchesLive() const noexcept;

  cx::ViewRoot *root_ = nullptr;
  AppActions *app_ = nullptr;
  MessageView *live_ = nullptr;
  stl::Vector<MessageView *> spare_;
  bool streaming_ = false;
  cx::View *selectionAnchorView_ = nullptr;
  cx::View *selectionFocusView_ = nullptr;
  u32 selectionAnchorOffset_ = 0;
  u32 selectionFocusOffset_ = 0;
  bool selecting_ = false;
  bool lastClickValid_ = false;
  cx::View *lastClickView_ = nullptr;
  cx::Point lastClickPoint_{};
  u64 lastClickUs_ = 0;
  u32 clickCount_ = 1;
  // A double/triple click selects a word/paragraph on press; until the button
  // is released, moving the pointer extends that base range without ever
  // cutting it.
  cx::View *baseAnchorView_ = nullptr;
  u32 baseAnchorOffset_ = 0;
  cx::View *baseFocusView_ = nullptr;
  u32 baseFocusOffset_ = 0;
};

// A right-click menu over the transcript. While open it is a full-window
// overlay that catches every mouse event (so a click outside dismisses it
// without activating the pane behind), paints only its small box and restores
// focus to the transcript when it closes.
class ContextMenu : public cx::View {
public:
  ContextMenu() noexcept;
  ~ContextMenu() override;

  void openTranscript(cx::Point anchor, MessageList *list);
  void openInput(cx::Point anchor, cx::TextArea *input);
  void openRow(cx::Point anchor, AppActions *app,
               chat::Conversation *conversation);
  void openModel(cx::Point anchor, AppActions *app);
  void openEffort(cx::Point anchor, AppActions *app);
  void close();
  bool isOpen() const noexcept;

  cx::Rect itemBounds(u32 index) const;

  cx::View *hitTest(cx::Point point) override;
  cx::Cursor cursor() const override;
  bool onEvent(cx::Event const &event) override;
  bool onWheel(cx::Event const &event) override;
  bool onKeyDown(cx::Event const &event) override;

protected:
  void paint(cx::DrawList &out) const override;

private:
  enum class Target : u8 { Transcript, Input, Row, Model, Effort };

  u32 itemCount() const noexcept;
  stl::StringView itemLabel(u32 index) const noexcept;
  u32 visibleCount() const noexcept;
  bool itemSelected(u32 index) const noexcept;
  void ensureVisible(int index) noexcept;
  cx::Rect box() const;
  int itemAt(cx::Point point) const;
  bool itemEnabled(u32 index) const;
  void activate(u32 index);

  MessageList *list_ = nullptr;
  cx::TextArea *input_ = nullptr;
  AppActions *app_ = nullptr;
  chat::Conversation *conversation_ = nullptr;
  Target target_ = Target::Transcript;
  cx::Point anchor_{};
  int hover_ = -1;
  u32 scrollTop_ = 0;
  bool open_ = false;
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
  cx::Button *clearButton() const noexcept;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  void apply();
  void close();
  void clear();

  AppActions *app_ = nullptr;
  cx::Label *heading_ = nullptr;
  cx::Label *titleCaption_ = nullptr;
  cx::String *title_ = nullptr;
  cx::Label *promptCaption_ = nullptr;
  cx::TextArea *prompt_ = nullptr;
  cx::Button *apply_ = nullptr;
  cx::Button *back_ = nullptr;
  cx::Button *clear_ = nullptr;
};

// The main pane: a quiet header with the chat title, the transcript (or the
// settings pane), and the rounded composer with its model chip and send button.
class MainPane : public cx::View {
public:
  MainPane() noexcept;
  ~MainPane() override;

  void build(cx::ViewRoot &root, AppActions *app);

  MessageList *messages() const noexcept;
  cx::TextArea *input() const noexcept;
  cx::Button *sendButton() const noexcept;
  cx::Button *modelPill() const noexcept;
  cx::Button *reasoningPill() const noexcept;
  cx::Button *effortPill() const noexcept;
  SettingsPane *settings() const noexcept;
  bool settingsVisible() const noexcept;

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
  void paint(cx::DrawList &out) const override;

private:
  void submit();
  void applyHeaderText();
  void openModelPicker();
  void openEffortPicker();

  AppActions *app_ = nullptr;
  cx::ViewRoot *root_ = nullptr;

  cx::Label *title_ = nullptr;
  ModelPill *model_ = nullptr;
  ModelPill *reasoning_ = nullptr;
  cx::Label *status_ = nullptr;
  stl::Buffer titleText_{};
  stl::Buffer modelText_{};
  stl::Buffer effortText_{};
  stl::Buffer statusText_{};
  stl::Buffer titleShown_{};
  stl::Buffer modelShown_{};
  stl::Buffer effortShown_{};
  stl::Buffer statusShown_{};
  bool titleDirty_ = true;
  bool modelDirty_ = true;
  bool effortDirty_ = true;
  bool statusDirty_ = true;
  cx::f32 titleFittedWidth_ = -1.0f;
  cx::f32 modelFittedWidth_ = -1.0f;
  cx::f32 effortFittedWidth_ = -1.0f;
  cx::f32 statusFittedWidth_ = -1.0f;
  cx::f32 titleWidth_ = 0.0f;
  cx::f32 modelWidth_ = 0.0f;
  cx::f32 effortWidth_ = 0.0f;
  cx::f32 statusWidth_ = 0.0f;

  MessageList *messages_ = nullptr;
  SettingsPane *settings_ = nullptr;
  bool settingsVisible_ = false;

  cx::TextArea *input_ = nullptr;
  cx::Button *send_ = nullptr;
  bool streaming_ = false;
  cx::f32 footerHeight_ = 48.0f;
  cx::Rect composer_{};
  cx::Rect composerRow_{};
  cx::Rect body_{};
  bool hasLayout_ = false;
};

// The window root: sidebar on the left, main pane on the right.
class ChatRoot : public cx::View {
public:
  ChatRoot() noexcept;
  ~ChatRoot() override;

  void build(cx::ViewRoot &root, AppActions *app);

  Sidebar *sidebar() const noexcept;
  MainPane *main() const noexcept;
  ContextMenu *contextMenu() const noexcept;

  // Opens the "..." menu for a sidebar conversation at a window-space anchor.
  void openChatMenu(chat::Conversation *conversation, cx::Point anchor);
  // Opens the composer pickers above their pill; anchor.y is the menu bottom.
  void openModelMenu(cx::Point anchor);
  void openEffortMenu(cx::Point anchor);

  void paint(cx::DrawList &out) const override;
  bool onEvent(cx::Event const &event) override;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;

private:
  AppActions *app_ = nullptr;
  Sidebar *sidebar_ = nullptr;
  MainPane *main_ = nullptr;
  ContextMenu *menu_ = nullptr;
};
} // namespace chatui
