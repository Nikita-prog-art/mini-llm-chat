#include <app/chat/ui.h>

#include <mol/bricks/theme.h>
#include <mol/text/text.h>

#include <stdio.h>
#include <stdlib.h>

namespace chatui {
using cx::f32;

namespace {
cx::f32 lineHeight() {
  return cx::bricksTextBackend()
      .metrics(cx::bricksTheme().textStyle)
      .lineHeight;
}

f32 measureHeight(cx::View *view, f32 width) {
  return view->measure(cx::Constraints{width, cx::unboundedSize}).h;
}

void setMutedLabel(cx::Label *label) { label->setMuted(true); }

// Width a user bubble may take: the assistant answer uses the whole
// column, the user's own words are inset so the conversation reads as a
// dialogue even before the theme has two bubble tones.
constexpr f32 userBubbleShare = 0.88f;
} // namespace

// ---- buttons -------------------------------------------------------------

NewChatButton::NewChatButton(AppActions *app) : app_(app) {
  setLabel(cx::StringView(u8"+  New chat"));
  setAlign(cx::TextAlign::Start);
  setClick(cx::actionOf(this, &NewChatButton::click));
}

void NewChatButton::click() {
  if (app_ != nullptr) {
    app_->newChat();
  }
}

namespace {
// Sidebar-width label: a long title is cut on an editing-cluster boundary and
// gets an ellipsis, so a Button never paints past its row into the delete
// button next to it.
stl::Buffer shortenLabel(stl::StringView text, u32 maxBytes) {
  if (text.length() <= maxBytes) {
    return stl::Buffer(text);
  }

  u32 end = 0;

  for (u32 next = cx::nextClusterBoundary(text, 0);
       next != 0 && next <= maxBytes;
       next = cx::nextClusterBoundary(text, next)) {
    end = next;
  }

  stl::Buffer out;

  out.append(text.data(), end);
  out.append(u8"\xE2\x80\xA6", 3);

  return out;
}

// Labels do not clip their text, so a value wider than its arranged box paints
// over the next label (the header status ended up under the model name). The
// header fits its text to the box; clipping is the last line of defence for a
// frame arranged between two sizes.
class HeaderLabel : public cx::Label {
public:
  void paint(cx::DrawList &out) const override {
    out.clip(bounds());
    cx::Label::paint(out);
    out.unclip();
  }
};
} // namespace

ChatButton::ChatButton(AppActions *app, chat::Conversation *conversation)
    : app_(app), conversation_(conversation) {
  // The label holds a view, and the button is built before it is attached to a
  // root (so there is no pool to intern into yet): it keeps the shortened title
  // itself, which lives exactly as long as the button.
  label_ = shortenLabel(conversation != nullptr
                            ? stl::StringView(conversation->title)
                            : stl::StringView(u8"New chat"),
                        22);

  setLabel(stl::StringView(label_));
  setAlign(cx::TextAlign::Start);
  setClick(cx::actionOf(this, &ChatButton::click));
}

chat::Conversation *ChatButton::conversation() const noexcept {
  return conversation_;
}

void ChatButton::paint(cx::DrawList &out) const {
  cx::Button::paint(out);

  if (app_ == nullptr || !app_->isActiveChat(conversation_)) {
    return;
  }

  const cx::Theme &theme = cx::bricksTheme();
  const cx::Rect box = bounds();

  out.round(cx::Rect{box.x + 3.0f, box.y + 5.0f, 3.0f, box.h - 10.0f},
            theme.radius, theme.focusRing);
}

void ChatButton::click() {
  if (app_ != nullptr && conversation_ != nullptr) {
    app_->selectChat(conversation_);
  }
}

DeleteChatButton::DeleteChatButton(AppActions *app,
                                   chat::Conversation *conversation)
    : app_(app), conversation_(conversation) {
  setLabel(cx::StringView(u8"\xC3\x97"));
  setClick(cx::actionOf(this, &DeleteChatButton::click));
}

void DeleteChatButton::click() {
  if (app_ != nullptr && conversation_ != nullptr) {
    app_->deleteChat(conversation_);
  }
}

ModelButton::ModelButton(AppActions *app, stl::StringView model)
    : app_(app), model_(model) {
  setLabel(cx::StringView(model_));
  setAlign(cx::TextAlign::Start);
  setClick(cx::actionOf(this, &ModelButton::click));
}

void ModelButton::click() {
  if (app_ != nullptr) {
    app_->selectModel(stl::StringView(model_));
  }
}

void ModelButton::paint(cx::DrawList &out) const {
  cx::Button::paint(out);

  if (app_ == nullptr || !app_->isActiveModel(stl::StringView(model_))) {
    return;
  }

  const cx::Theme &theme = cx::bricksTheme();
  const cx::Rect box = bounds();

  out.round(cx::Rect{box.x + 3.0f, box.y + 5.0f, 3.0f, box.h - 10.0f},
            theme.radius, theme.focusRing);
}

// ---- ChatRow -------------------------------------------------------------

ChatRow::ChatRow() noexcept = default;

ChatRow::~ChatRow() = default;

void ChatRow::build(cx::ViewRoot &root, AppActions *app,
                    chat::Conversation *conversation) {
  title_ = root.make<ChatButton>(app, conversation);
  remove_ = root.make<DeleteChatButton>(app, conversation);

  addChild(title_);
  addChild(remove_);
}

ChatButton *ChatRow::titleButton() const noexcept { return title_; }

DeleteChatButton *ChatRow::deleteButton() const noexcept { return remove_; }

cx::Size ChatRow::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? sidebarWidth : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, height_}, constraints);
}

void ChatRow::arrangeContent(cx::Rect content) {
  if (title_ == nullptr || remove_ == nullptr) {
    return;
  }

  const f32 gap = 4.0f;
  const f32 deleteWidth = content.w > deleteButtonWidth + gap
                              ? deleteButtonWidth
                              : content.w * 0.3f;
  const f32 titleWidth = content.w - deleteWidth - gap;

  title_->arrange(cx::Rect{content.x, content.y,
                           titleWidth > 1.0f ? titleWidth : 1.0f, content.h});
  remove_->arrange(cx::Rect{content.x + content.w - deleteWidth, content.y,
                            deleteWidth, content.h});
}

// ---- Sidebar -------------------------------------------------------------

Sidebar::Sidebar() noexcept : modelsPool_(stl::ObjPool::fromMemory()) {
  setClipsChildren(true);
  setPadding(columnPadding);
}

Sidebar::~Sidebar() = default;

void Sidebar::build(cx::ViewRoot &root, AppActions *app) {
  app_ = app;
  root_ = &root;
}

void Sidebar::clearChildren() {
  while (childCount() > 0) {
    removeChild(child(0));
  }
}

void Sidebar::appendRow(cx::View *row) {
  if (row == nullptr) {
    return;
  }

  addChild(row);
}

void Sidebar::setModels(stl::StringView const *models, size_t count) {
  modelsPool_ = stl::ObjPool::fromMemory();
  models_.clear();

  for (size_t i = 0; i < count; ++i) {
    models_.pushBack(modelsPool_->intern(models[i]));
  }

  modelsShown_ = count;
  syncedRevision_ = 0;
}

void Sidebar::setStatus(stl::StringView text) {
  if (stl::StringView(status_) == text) {
    return;
  }

  status_ = stl::Buffer(text);
  syncedRevision_ = 0;
  invalidate();
}

stl::StringView Sidebar::interned(stl::StringView text) const {
  return root_ != nullptr ? root_->intern(text) : stl::StringView();
}

void Sidebar::sync() {
  if (app_ == nullptr || root_ == nullptr) {
    return;
  }

  const u64 revision = app_->store().revision();

  if (syncedRevision_ == revision) {
    return;
  }
  syncedRevision_ = revision;

  clearChildren();

  auto *newChat = root_->make<NewChatButton>(app_);

  addChild(newChat);

  for (u32 i = 0; i < app_->store().count(); ++i) {
    chat::Conversation *conversation = app_->store().at(i);

    auto *row = root_->make<ChatRow>();

    row->build(*root_, app_, conversation);
    addChild(row);
  }

  auto *settingsCaption = root_->make<cx::Label>();

  settingsCaption->setText(cx::StringView(u8"Chat"));
  setMutedLabel(settingsCaption);
  addChild(settingsCaption);

  auto *settingsButton = root_->make<cx::Button>();

  settingsButton->setLabel(cx::StringView(u8"System prompt"));
  settingsButton->setAlign(cx::TextAlign::Start);
  settingsButton->setClick(cx::actionOf(app_, &AppActions::toggleSettings));
  addChild(settingsButton);

  auto *clearButton = root_->make<cx::Button>();

  clearButton->setLabel(cx::StringView(u8"Clear this chat"));
  clearButton->setAlign(cx::TextAlign::Start);
  clearButton->setClick(cx::actionOf(app_, &AppActions::clearChat));
  addChild(clearButton);

  // The model list is long; it comes last so the chat controls stay above the
  // fold.
  auto *modelsCaption = root_->make<cx::Label>();

  modelsCaption->setText(cx::StringView(u8"Models"));
  setMutedLabel(modelsCaption);
  addChild(modelsCaption);

  for (size_t i = 0; i < models_.length(); ++i) {
    auto *button = root_->make<ModelButton>(app_, models_[i]);

    addChild(button);
  }

  if (!status_.empty()) {
    auto *statusLabel = root_->make<cx::Label>();

    statusLabel->setText(interned(stl::StringView(status_)));
    setMutedLabel(statusLabel);
    addChild(statusLabel);
  }

  invalidate();
}

cx::Size Sidebar::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? sidebarWidth : constraints.maxWidth;
  const f32 inner = width - 2.0f * padding();
  f32 height = 0.0f;

  for (size_t i = 0; i < childCount(); ++i) {
    height += measureHeight(child(i), inner);

    if (i + 1 < childCount()) {
      height += rowGap;
    }
  }

  return cx::clampSize(cx::Size{width, height + 2.0f * padding()}, constraints);
}

void Sidebar::arrangeContent(cx::Rect content) {
  f32 y = content.y;
  const f32 width = content.w;

  for (size_t i = 0; i < childCount(); ++i) {
    cx::View *row = child(i);
    const f32 rowHeight =
        row->measure(cx::Constraints{width, cx::unboundedSize}).h;

    row->arrange(cx::Rect{content.x, y, width, rowHeight});
    y += rowHeight + rowGap;
  }

  setContentSize(cx::Size{content.w, y - content.y});
}

// ---- MessageView ---------------------------------------------------------

MessageView::MessageView() noexcept = default;

MessageView::~MessageView() = default;

void MessageView::build(cx::ViewRoot &root, chat::Message *message) {
  message_ = message;
  user_ = message != nullptr && message->role == chat::Role::User;

  who_ = root.make<cx::Label>();
  text_ = root.make<cx::Paragraph>();
  reasoning_ = root.make<cx::Paragraph>();

  who_->setText(user_
                    ? cx::StringView(u8"You")
                    : (message != nullptr && message->role == chat::Role::System
                           ? cx::StringView(u8"System")
                           : cx::StringView(u8"Assistant")));
  who_->setMuted(true);
  reasoning_->setMuted(true);

  addChild(who_);
  addChild(reasoning_);
  addChild(text_);

  refresh();
}

chat::Message *MessageView::message() const noexcept { return message_; }

void MessageView::refresh() {
  if (message_ == nullptr || text_ == nullptr || reasoning_ == nullptr) {
    return;
  }

  const bool empty = message_->text.empty() && message_->reasoning.empty();
  stl::StringView shown = stl::StringView(message_->text);

  if (empty) {
    // A request that has not produced a token yet (or was stopped immediately)
    // keeps the bubble visible with a placeholder instead of a bare "Assistant"
    // caption.
    shown = stl::StringView(u8"\xE2\x80\xA6");
  }

  text_->setText(shown);
  reasoning_->setText(stl::StringView(message_->reasoning));
  hasReasoning_ = !message_->reasoning.empty();
}

f32 MessageView::innerWidth(cx::Rect content) const {
  const cx::Rect bubble =
      user_ ? cx::Rect{content.x + content.w * (1.0f - userBubbleShare),
                       content.y, content.w * userBubbleShare, content.h}
            : content;

  return bubble.w - 2.0f * bubblePadding;
}

cx::Rect MessageView::bubbleRect(cx::Rect content) const {
  if (!user_) {
    return content;
  }

  const f32 width = content.w * userBubbleShare;

  return cx::Rect{content.x + content.w - width, content.y, width, content.h};
}

cx::Size MessageView::measureContent(cx::Constraints constraints) const {
  if (message_ == nullptr) {
    return cx::clampSize(cx::Size{0.0f, 0.0f}, constraints);
  }

  const f32 width =
      constraints.unboundedWidth() ? 640.0f : constraints.maxWidth;
  const f32 bubbleWidth = user_ ? width * userBubbleShare : width;
  const f32 inner = bubbleWidth - 2.0f * bubblePadding;
  f32 height = 2.0f * bubblePadding + lineHeight();

  if (hasReasoning_) {
    height += bubbleGap + measureHeight(reasoning_, inner);
  }

  height += bubbleGap + measureHeight(text_, inner);

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void MessageView::arrangeContent(cx::Rect content) {
  if (message_ == nullptr || text_ == nullptr || who_ == nullptr ||
      reasoning_ == nullptr) {
    return;
  }

  bubble_ = bubbleRect(content);

  const cx::Rect inner{bubble_.x + bubblePadding, bubble_.y + bubblePadding,
                       bubble_.w - 2.0f * bubblePadding,
                       bubble_.h - 2.0f * bubblePadding};
  f32 y = inner.y;

  who_->arrange(cx::Rect{inner.x, y, inner.w, lineHeight()});
  y += lineHeight() + bubbleGap;

  if (hasReasoning_) {
    const f32 h = measureHeight(reasoning_, inner.w);

    reasoning_->arrange(cx::Rect{inner.x, y, inner.w, h});
    y += h + bubbleGap;
  }

  text_->arrange(cx::Rect{inner.x, y, inner.w, measureHeight(text_, inner.w)});
}

void MessageView::paint(cx::DrawList &out) const {
  if (message_ == nullptr) {
    return;
  }

  const cx::Theme &theme = cx::bricksTheme();
  cx::Color tone = theme.surface;

  if (user_) {
    tone = cx::blend(theme.surface, theme.accent, 0.55f);
  } else if (message_->role == chat::Role::System) {
    tone = cx::blend(theme.surface, theme.pageBackground, 0.4f);
  }

  out.round(bubble_, theme.radius, tone);
}

// ---- MessageList ---------------------------------------------------------

MessageList::MessageList() noexcept {
  setClipsChildren(true);
  setPadding(columnPadding);
}

MessageList::~MessageList() = default;

void MessageList::build(cx::ViewRoot &root) { root_ = &root; }

void MessageList::clearChildren() {
  while (childCount() > 0) {
    removeChild(child(0));
  }

  live_ = nullptr;
}

void MessageList::sync(chat::ChatStore &store) {
  if (root_ == nullptr) {
    return;
  }

  clearChildren();

  chat::Conversation const *conversation = store.activeConversation();

  if (conversation == nullptr) {
    return;
  }

  for (size_t i = 0; i < conversation->messages.length(); ++i) {
    chat::Message *message = conversation->messages[i];

    auto *bubble = root_->make<MessageView>();

    bubble->build(*root_, message);
    addChild(bubble);

    if (message->role == chat::Role::Assistant &&
        i + 1 == conversation->messages.length()) {
      live_ = bubble;
    }
  }

  stickToBottom_ = true;
  invalidate();
}

void MessageList::updateLive(stl::StringView text, stl::StringView reasoning) {
  if (live_ == nullptr) {
    return;
  }

  // The controller passes the deltas for tests; the message pointer the
  // bubble holds already carries the accumulated text, so refresh() is the
  // single source of truth.
  (void)text;
  (void)reasoning;

  live_->refresh();
}

void MessageList::scrollToBottom() {
  const cx::Point limit = maxScroll();

  scrollBy(0.0f, limit.y - scrollOffset().y);
  stickToBottom_ = true;
}

void MessageList::paint(cx::DrawList &out) const {
  out.rect(bounds(), cx::bricksTheme().pageBackground);
  paintIndicators(out);

  if (childCount() != 0) {
    return;
  }

  const cx::Theme &theme = cx::bricksTheme();
  const cx::TextMetrics metrics =
      cx::bricksTextBackend().metrics(theme.textStyle);
  const cx::Rect box = bounds();
  const cx::Rect inner{box.x + columnPadding, box.y + columnPadding,
                       box.w - 2.0f * columnPadding,
                       box.h - 2.0f * columnPadding};

  out.text(cx::Point{inner.x, inner.y + metrics.ascent},
           cx::StringView(u8"Start the conversation: type a message below and "
                          u8"press Enter."),
           theme.muted);
}

cx::Size MessageList::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 720.0f : constraints.maxWidth;
  const f32 inner = width - 2.0f * padding();
  f32 height = 2.0f * padding();

  for (size_t i = 0; i < childCount(); ++i) {
    height += measureHeight(child(i), inner);

    if (i + 1 < childCount()) {
      height += messageGap;
    }
  }

  return cx::clampSize(cx::Size{width, height},
                       cx::Constraints{width, constraints.maxHeight});
}

void MessageList::arrangeContent(cx::Rect content) {
  // Limit of the previous frame, before this pass re-arranges (and therefore
  // grows) the children: comparing the offset against the *new* extent would
  // read as "the reader scrolled away" on every streaming update.
  const cx::Point previousLimit = maxScroll();

  f32 y = content.y;
  const f32 width = content.w;

  for (size_t i = 0; i < childCount(); ++i) {
    cx::View *bubble = child(i);
    const f32 bubbleHeight =
        bubble->measure(cx::Constraints{width, cx::unboundedSize}).h;

    bubble->arrange(cx::Rect{content.x, y, width, bubbleHeight});
    y += bubbleHeight + messageGap;
  }

  const f32 total = y - content.y - (childCount() > 0 ? messageGap : 0.0f);

  contentHeight_ = total;

  // A wheel-up before this arrange moved the offset off the old bottom: honour
  // the reader's position instead of yanking them back while tokens stream in.
  if (stickToBottom_ && previousLimit.y - scrollOffset().y > 12.0f) {
    stickToBottom_ = false;
  }

  setContentSize(cx::Size{content.w, total});

  const cx::Point limit = maxScroll();

  if (limit.y - scrollOffset().y < 2.0f) {
    stickToBottom_ = true;
  }

  if (stickToBottom_ && scrollOffset().y < limit.y) {
    scrollBy(0.0f, limit.y - scrollOffset().y);
  }
}

// ---- SettingsPane --------------------------------------------------------

SettingsPane::SettingsPane() noexcept { setPadding(columnPadding); }

SettingsPane::~SettingsPane() = default;

void SettingsPane::build(cx::ViewRoot &root, AppActions *app,
                         chat::ChatStore &store) {
  app_ = app;

  heading_ = root.make<cx::Label>();
  heading_->setText(cx::StringView(u8"Settings"));

  titleCaption_ = root.make<cx::Label>();
  titleCaption_->setText(cx::StringView(u8"Chat title"));
  titleCaption_->setMuted(true);

  title_ = root.make<cx::String>();
  title_->setHint(cx::StringView(u8"Chat title"));
  title_->setSubmit(cx::actionOf(this, &SettingsPane::apply));

  promptCaption_ = root.make<cx::Label>();
  promptCaption_->setText(
      cx::StringView(u8"System prompt (sent with every request)"));
  promptCaption_->setMuted(true);

  prompt_ = root.make<cx::TextArea>();
  prompt_->setHint(cx::StringView(u8"e.g. Answer in Russian, be concise."));
  prompt_->setRows(6);

  apply_ = root.make<cx::Button>();
  apply_->setLabel(cx::StringView(u8"Save"));
  apply_->setClick(cx::actionOf(this, &SettingsPane::apply));

  back_ = root.make<cx::Button>();
  back_->setLabel(cx::StringView(u8"Back"));
  back_->setClick(cx::actionOf(this, &SettingsPane::close));

  addChild(heading_);
  addChild(titleCaption_);
  addChild(title_);
  addChild(promptCaption_);
  addChild(prompt_);
  addChild(apply_);
  addChild(back_);

  reload(store);
}

void SettingsPane::reload(chat::ChatStore &store) {
  chat::Conversation const *conversation = store.activeConversation();

  if (title_ != nullptr) {
    title_->setValue(conversation != nullptr
                         ? stl::StringView(conversation->title)
                         : stl::StringView(u8""));
  }
  if (prompt_ != nullptr) {
    prompt_->setValue(store.systemPrompt());
  }
}

cx::TextArea *SettingsPane::systemPromptField() const noexcept {
  return prompt_;
}

cx::String *SettingsPane::titleField() const noexcept { return title_; }

void SettingsPane::apply() {
  if (app_ == nullptr || title_ == nullptr || prompt_ == nullptr) {
    return;
  }

  app_->applySettings(title_->Value(), prompt_->Value());
}

void SettingsPane::close() {
  if (app_ != nullptr) {
    app_->toggleSettings();
  }
}

cx::Size SettingsPane::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 640.0f : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, constraints.unboundedHeight()
                                           ? 480.0f
                                           : constraints.maxHeight},
                       constraints);
}

void SettingsPane::arrangeContent(cx::Rect content) {
  f32 y = content.y;

  heading_->arrange(cx::Rect{content.x, y, content.w, lineHeight()});
  y += lineHeight() + rowGap;

  titleCaption_->arrange(cx::Rect{content.x, y, content.w, lineHeight()});
  y += lineHeight() + 2.0f;

  title_->arrange(cx::Rect{content.x, y, content.w,
                           lineHeight() + 2.0f * cx::bricksTheme().insetY});
  y += title_->bounds().h + rowGap;

  promptCaption_->arrange(cx::Rect{content.x, y, content.w, lineHeight()});
  y += lineHeight() + 2.0f;

  const f32 buttonsHeight = lineHeight() + 2.0f * cx::bricksTheme().insetY;
  const f32 promptHeight = content.bottom() - y - rowGap - buttonsHeight;

  prompt_->arrange(cx::Rect{content.x, y, content.w,
                            promptHeight > 40.0f ? promptHeight : 40.0f});
  y = content.bottom() - buttonsHeight;

  const f32 buttonWidth = 120.0f;

  apply_->arrange(cx::Rect{content.x, y, buttonWidth, buttonsHeight});
  back_->arrange(cx::Rect{content.x + buttonWidth + rowGap, y, buttonWidth,
                          buttonsHeight});
}

// ---- MainPane ------------------------------------------------------------

MainPane::MainPane() noexcept { setPadding(0.0f); }

MainPane::~MainPane() = default;

void MainPane::build(cx::ViewRoot &root, AppActions *app) {
  app_ = app;
  root_ = &root;

  title_ = root.make<HeaderLabel>();
  title_->setText(cx::StringView(u8"mini-llm-chat"));

  model_ = root.make<HeaderLabel>();
  model_->setMuted(true);

  status_ = root.make<HeaderLabel>();
  status_->setMuted(true);

  settingsButton_ = root.make<cx::Button>();
  settingsButton_->setLabel(cx::StringView(u8"Settings"));
  settingsButton_->setClick(cx::actionOf(app_, &AppActions::toggleSettings));

  clearButton_ = root.make<cx::Button>();
  clearButton_->setLabel(cx::StringView(u8"Clear"));
  clearButton_->setClick(cx::actionOf(app_, &AppActions::clearChat));

  messages_ = root.make<MessageList>();
  messages_->build(root);

  settings_ = root.make<SettingsPane>();
  settings_->build(root, app, app->store());

  input_ = root.make<cx::TextArea>();
  input_->setHint(cx::StringView(
      u8"Write a message; Enter sends, Shift+Enter breaks the line"));
  input_->setRows(2);
  input_->setMaxHeight(footerMaxHeight);
  input_->setSubmit(cx::actionOf(this, &MainPane::submitInput));

  send_ = root.make<cx::Button>();
  send_->setLabel(cx::StringView(u8"Send"));
  send_->setClick(cx::actionOf(this, &MainPane::submit));

  addChild(title_);
  addChild(model_);
  addChild(status_);
  addChild(settingsButton_);
  addChild(clearButton_);
  addChild(messages_);
  addChild(input_);
  addChild(send_);
}

MessageList *MainPane::messages() const noexcept { return messages_; }

cx::TextArea *MainPane::input() const noexcept { return input_; }

cx::Button *MainPane::sendButton() const noexcept { return send_; }

SettingsPane *MainPane::settings() const noexcept { return settings_; }

void MainPane::submit() {
  if (app_ == nullptr) {
    return;
  }

  if (streaming_) {
    app_->stop();
  } else {
    app_->submit();
  }
}

void MainPane::submitInput() {
  if (app_ != nullptr) {
    app_->submit();
  }
}

void MainPane::focusInput() {
  if (input_ != nullptr) {
    input_->focus();
  }
}

stl::StringView MainPane::interned(stl::StringView text) const {
  cx::ViewRoot *root = this->root();

  return root != nullptr ? root->intern(text) : stl::StringView();
}

void MainPane::applyHeaderText() {
  // Fit each header value into the width its label will be arranged at. Labels
  // do not clip on their own, and a fixed byte budget is wrong for other fonts,
  // densities and window widths.
  const auto fit = [](stl::StringView text, cx::f32 maxWidth) -> stl::Buffer {
    if (maxWidth <= 8.0f || text.empty()) {
      return stl::Buffer();
    }

    cx::TextBackend &backend = cx::bricksTextBackend();
    const cx::TextStyle style = cx::bricksTheme().textStyle;

    if (backend.shape(text, style).width <= maxWidth) {
      return stl::Buffer(text);
    }

    for (u32 bytes = static_cast<u32>(text.length()); bytes > 1; --bytes) {
      stl::Buffer candidate = shortenLabel(text, bytes - 1);

      if (backend.shape(stl::StringView(candidate), style).width <= maxWidth) {
        return candidate;
      }
    }

    return shortenLabel(text, 1);
  };

  // A label holds a view, and the fitted text is built here: intern it in the
  // tree's pool so the view outlives this call and the previous one stays
  // readable while the label is compared against it.
  if (title_ != nullptr) {
    title_->setText(interned(fit(stl::StringView(titleText_), titleWidth_ - 6.0f)));
  }
  if (model_ != nullptr) {
    model_->setText(interned(fit(stl::StringView(modelText_), modelWidth_ - 6.0f)));
  }
  if (status_ != nullptr) {
    status_->setText(interned(fit(stl::StringView(statusText_), statusWidth_ - 6.0f)));
  }
}

void MainPane::setStatus(stl::StringView text, bool error) {
  statusText_ = stl::Buffer(text);

  if (status_ != nullptr) {
    status_->setMuted(!error);
  }

  applyHeaderText();
}

void MainPane::setStreaming(bool streaming) {
  streaming_ = streaming;

  if (send_ != nullptr) {
    send_->setLabel(streaming ? cx::StringView(u8"Stop")
                              : cx::StringView(u8"Send"));
  }
  if (input_ != nullptr) {
    input_->setDisabled(streaming);
  }
}

void MainPane::sync(chat::ChatStore &store, bool settingsVisible) {
  chat::Conversation const *conversation = store.activeConversation();

  titleText_ =
      stl::Buffer(conversation != nullptr ? stl::StringView(conversation->title)
                                          : stl::StringView(u8"mini-llm-chat"));
  modelText_ = stl::Buffer(store.model());
  applyHeaderText();

  if (settingsVisible != settingsVisible_) {
    settingsVisible_ = settingsVisible;

    if (settingsVisible_) {
      removeChild(messages_);
      addChild(settings_);
      settings_->reload(store);
    } else {
      removeChild(settings_);
      addChild(messages_);
    }

    invalidate();
  }

  if (messages_ != nullptr) {
    messages_->sync(store);
  }
}

void MainPane::syncLive(chat::ChatStore &store) {
  chat::Conversation const *conversation = store.activeConversation();

  if (messages_ == nullptr || conversation == nullptr ||
      conversation->messages.empty()) {
    return;
  }

  chat::Message const *last = conversation->messages.back();

  if (last->role == chat::Role::Assistant) {
    messages_->updateLive(stl::StringView(last->text),
                          stl::StringView(last->reasoning));
  }
}

cx::Size MainPane::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 800.0f : constraints.maxWidth;
  const f32 height =
      constraints.unboundedHeight() ? 700.0f : constraints.maxHeight;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void MainPane::arrangeContent(cx::Rect content) {
  const cx::Theme &theme = cx::bricksTheme();
  const f32 padding = theme.padding;
  const f32 buttonHeight = lineHeight() + 2.0f * theme.insetY;
  const f32 header = headerHeight > buttonHeight ? headerHeight : buttonHeight;
  const f32 gap = theme.gap;

  // Header: one line - title, active model, status, then the two buttons.
  const f32 buttonWidth = 96.0f;
  const f32 headerRight = content.right() - padding;
  const f32 headerTop = content.y + (header - lineHeight()) * 0.5f;
  const f32 titleWidth = content.w * 0.32f;
  const f32 modelWidth = content.w * 0.2f;
  const f32 statusWidth = content.w - 2.0f * padding - 2.0f * buttonWidth -
                          2.0f * gap - titleWidth - modelWidth;

  titleWidth_ = titleWidth;
  modelWidth_ = modelWidth;
  statusWidth_ = statusWidth > 0.0f ? statusWidth : 0.0f;
  applyHeaderText();

  title_->arrange(
      cx::Rect{content.x + padding, headerTop, titleWidth, lineHeight()});
  model_->arrange(cx::Rect{content.x + padding + titleWidth, headerTop,
                           modelWidth, lineHeight()});
  status_->arrange(
      cx::Rect{content.x + padding + titleWidth + modelWidth, headerTop,
               statusWidth > 20.0f ? statusWidth : 20.0f, lineHeight()});

  clearButton_->arrange(cx::Rect{headerRight - buttonWidth, headerTop,
                                 buttonWidth, buttonHeight});
  settingsButton_->arrange(cx::Rect{headerRight - 2.0f * buttonWidth - gap,
                                    headerTop, buttonWidth, buttonHeight});

  const f32 footerWidth = content.w - 2.0f * padding;
  const f32 inputWidth = footerWidth - sendButtonWidth - gap;

  if (input_ != nullptr) {
    const f32 measured =
        input_->measure(cx::Constraints{inputWidth, footerMaxHeight}).h;

    footerHeight_ = measured > 44.0f ? measured : 44.0f;
  }

  const f32 footerY = content.bottom() - padding - footerHeight_;
  const f32 bodyTop = content.y + header + gap;
  const f32 bodyHeight = footerY - gap - bodyTop;

  const cx::Rect body{content.x + padding, bodyTop, content.w - 2.0f * padding,
                      bodyHeight > 40.0f ? bodyHeight : 40.0f};

  if (settingsVisible_) {
    settings_->arrange(body);
  } else {
    messages_->arrange(body);
  }

  input_->arrange(
      cx::Rect{content.x + padding, footerY, inputWidth, footerHeight_});
  send_->arrange(cx::Rect{content.right() - padding - sendButtonWidth, footerY,
                          sendButtonWidth, footerHeight_});
}

// ---- ChatRoot ------------------------------------------------------------

ChatRoot::ChatRoot() noexcept = default;

ChatRoot::~ChatRoot() = default;

void ChatRoot::build(cx::ViewRoot &root, AppActions *app) {
  sidebar_ = root.make<Sidebar>();
  sidebar_->build(root, app);

  main_ = root.make<MainPane>();
  main_->build(root, app);

  addChild(sidebar_);
  addChild(main_);
}

Sidebar *ChatRoot::sidebar() const noexcept { return sidebar_; }

MainPane *ChatRoot::main() const noexcept { return main_; }

cx::Size ChatRoot::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 1200.0f : constraints.maxWidth;
  const f32 height =
      constraints.unboundedHeight() ? 800.0f : constraints.maxHeight;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void ChatRoot::paint(cx::DrawList &out) const {
  // The two panes paint their own surfaces, but the header strip between them
  // is backgroundless: without this a window that reuses its canvas keeps the
  // previous frame's text under the new one.
  out.rect(bounds(), cx::bricksTheme().pageBackground);
  cx::View::paint(out);
}

void ChatRoot::arrangeContent(cx::Rect content) {
  sidebar_->arrange(cx::Rect{content.x, content.y, sidebarWidth, content.h});
  main_->arrange(cx::Rect{content.x + sidebarWidth, content.y,
                          content.w - sidebarWidth, content.h});
}
} // namespace chatui
