#include <app/chat/app.h>

#include <app/chat/ui.h>

#include <app/chat/json.h>

#include <mol/bricks/text_area.h>
#include <mol/bricks/theme.h>

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace chatapp {
namespace {
stl::Buffer withSuffix(stl::StringView path, stl::StringView suffix) {
  stl::Buffer out(path);

  out.append(suffix.data(), suffix.length());
  return out;
}

bool statePathExists(stl::StringView path) {
  stl::Buffer pathZ(path);

  pathZ.cStr();
#ifdef _WIN32
  return ::_access(reinterpret_cast<const char *>(pathZ.data()), 0) == 0;
#else
  return ::access(reinterpret_cast<const char *>(pathZ.data()), F_OK) == 0;
#endif
}

bool backupStateFile(stl::StringView path, stl::StringView backup) {
  stl::Buffer fromZ(path);
  stl::Buffer toZ(backup);

  fromZ.cStr();
  toZ.cStr();

  FILE *from = fopen(reinterpret_cast<const char *>(fromZ.data()), "rb");

  if (from == nullptr) {
    return false;
  }

  FILE *to = fopen(reinterpret_cast<const char *>(toZ.data()), "wb");

  if (to == nullptr) {
    fclose(from);
    return false;
  }

  u8 chunk[8192];
  bool ok = true;

  for (;;) {
    const size_t read = fread(chunk, 1, sizeof(chunk), from);

    if (read != 0 && fwrite(chunk, 1, read, to) != read) {
      ok = false;
      break;
    }
    if (read < sizeof(chunk)) {
      break;
    }
  }

  if (ok && fflush(to) != 0) {
    ok = false;
  }
  if (fclose(to) != 0) {
    ok = false;
  }
  if (fclose(from) != 0) {
    ok = false;
  }

  if (!ok) {
    remove(reinterpret_cast<const char *>(toZ.data()));
  }

  return ok;
}
} // namespace

ChatApp::ChatApp(cx::ViewRoot &root, stl::StringView baseUrl,
                 stl::StringView statePath, stl::ObjPool *pool,
                 stl::CoroExecutor *exec)
    : ownedPool_(pool == nullptr ? stl::ObjPool::fromMemory()
                                 : stl::ObjPool::Ref{}),
      pool_(pool != nullptr ? pool : ownedPool_.mutPtr()),
      root_(root),
      store_(pool_),
      chatClient_(pool_, exec),
      modelsClient_(pool_, exec) {
  baseUrl_.bindPool(pool_);
  statePath_.bindPool(pool_);
  loadNotice_.bindPool(pool_);
  statusText_.bindPool(pool_);
  baseUrl_ = baseUrl;
  statePath_ = statePath;
  // Load the saved document next to the running program; the path is a
  // parameter so tests and screenshots use a throwaway state. If a readable
  // file exists but does not parse, keep it as .bak before the fresh store is
  // ever written back; if even that fails, do not overwrite it at all.
  if (!statePath_.empty() && !store_.load(statePath_.view()) &&
      statePathExists(statePath_.view())) {
    stl::Buffer backup = withSuffix(statePath_.view(),
                                    stl::StringView(u8".bak"));

    if (backupStateFile(statePath_.view(), stl::StringView(backup))) {
      const stl::StringView prefix(u8"Could not load saved chat; backup: ");

      loadNotice_.append(prefix.data(), prefix.length());
      loadNotice_.append(stl::StringView(backup));
    } else {
      savingBlocked_ = true;
      const stl::StringView message(
          u8"Could not load saved chat; saving disabled to protect the file");

      loadNotice_.append(message.data(), message.length());
    }
  }
}

ChatApp::~ChatApp() = default;

void ChatApp::build() {
  ui_ = chatui::ChatUi::create(root_, *this);
  root_.setRoot(ui_->view());
  ui_->main()->focusInput();
  uiRevision_ = 0;

  sync();
  startModels();
  if (!loadNotice_.empty()) {
    setStatus(loadNotice_.view(), true);
  } else if (!modelsRequestActive() && statusText_.empty()) {
    setStatus(stl::StringView(u8"Ready"), false);
  }
  save();
}

chat::ChatStore &ChatApp::store() noexcept { return store_; }

cx::ViewRoot &ChatApp::viewRoot() noexcept { return root_; }

chatui::ChatUi *ChatApp::ui() const noexcept { return ui_; }

stl::StringView ChatApp::statePath() const noexcept {
  return statePath_.view();
}

stl::StringView ChatApp::baseUrl() const noexcept {
  return baseUrl_.view();
}

stl::StringView ChatApp::statusText() const noexcept {
  return statusText_.view();
}

bool ChatApp::statusError() const noexcept { return statusError_; }

bool ChatApp::chatRequestActive() const noexcept {
  return chatClient_.active();
}

bool ChatApp::chatRequestFailed() const noexcept { return chatFailed_; }

bool ChatApp::modelsRequestActive() const noexcept {
  return modelsClient_.active();
}

bool ChatApp::busy() const noexcept {
  return chatClient_.active() || chatClient_.pending() ||
         modelsClient_.active() || modelsClient_.pending();
}

bool ChatApp::pollChatDeltas() {
  chat::ChatDelta delta;
  bool any = false;

  while (chatClient_.poll(delta)) {
    any = true;
    if (!delta.reasoning.empty()) {
      onChatReasoning(delta.reasoning);
    }
    if (!delta.content.empty()) {
      onChatContent(delta.content);
    }
  }

  return any;
}

void ChatApp::pumpResponses() {
  (void)pollChatDeltas();

  if (chat::ChatResult const *result = chatClient_.result()) {
    if (!result->ok) {
      onChatError(result->error);
    } else {
      onChatFinished(result->finishReason);
    }
  }

  if (chat::ModelsResult const *result = modelsClient_.result()) {
    if (!result->ok) {
      onModelsError(result->error);
    } else {
      onModelsBody(result->body);
    }
  }
}

bool ChatApp::canStartReply() const noexcept {
  return ui_ != nullptr && ui_->main() != nullptr && !streaming_ &&
         !chatClient_.active() && !chatClient_.pending();
}

void ChatApp::sync() {
  if (ui_ == nullptr) {
    return;
  }

  pumpResponses();

  const u64 revision = store_.revision();

  if (revision != uiRevision_) {
    ui_->sidebar()->sync();
    ui_->main()->sync(store_, settingsVisible_);
    uiRevision_ = revision;
  } else {
    // The sidebar does its own cheap revision check.
    ui_->sidebar()->sync();
  }

  if (streaming_ && streamingMessage_ != nullptr) {
    ui_->main()->syncLive(store_);
  }
}

void ChatApp::startModels() {
  stl::Buffer error;

  if (!modelsClient_.start(baseUrl_.view(), error)) {
    ui_->sidebar()->setStatus(stl::StringView(error));
    setStatus(stl::StringView(error), true);
    return;
  }

  setStatus(stl::StringView(u8"Loading models..."), false);
}

void ChatApp::parseModels(stl::StringView json) {
  chat::JsonDoc doc(json);

  if (!doc.ok()) {
    if (loadNotice_.empty()) {
      setStatus(stl::StringView(u8"Model list: invalid JSON"), true);
    }
    return;
  }

  chat::JsonNode const *data = doc.get(stl::StringView(u8"data"));

  if (data == nullptr || data->type() != chat::JsonType::Array) {
    if (loadNotice_.empty()) {
      setStatus(stl::StringView(u8"Model list: no data array"), true);
    }
    return;
  }

  models_.clear();
  efforts_.clear();

  for (u32 i = 0; i < data->size(); ++i) {
    chat::JsonNode const *item = data->at(i);

    if (item == nullptr || item->type() != chat::JsonType::Object) {
      continue;
    }

    chat::JsonNode const *id = item->member(stl::StringView(u8"id"));

    if (id == nullptr || id->type() != chat::JsonType::String ||
        id->string().empty()) {
      continue;
    }

    ModelOption model{};
    model.id = pool_->intern(id->string());
    model.effortFirst = static_cast<u32>(efforts_.length());

    chat::JsonNode const *options =
        item->member(stl::StringView(u8"reasoning_options"));

    if (options != nullptr && options->type() == chat::JsonType::Array) {
      for (u32 optionIndex = 0; optionIndex < options->size();
           ++optionIndex) {
        chat::JsonNode const *option = options->at(optionIndex);

        if (option == nullptr || option->type() != chat::JsonType::Object) {
          continue;
        }

        chat::JsonNode const *type =
            option->member(stl::StringView(u8"type"));

        if (type == nullptr || type->type() != chat::JsonType::String ||
            type->string() != stl::StringView(u8"effort")) {
          continue;
        }

        chat::JsonNode const *values =
            option->member(stl::StringView(u8"values"));

        if (values == nullptr || values->type() != chat::JsonType::Array) {
          continue;
        }

        for (u32 valueIndex = 0; valueIndex < values->size(); ++valueIndex) {
          chat::JsonNode const *value = values->at(valueIndex);

          if (value == nullptr || value->type() != chat::JsonType::String ||
              value->string().empty()) {
            continue;
          }

          bool duplicate = false;

          for (u32 existing = 0; existing < model.effortCount; ++existing) {
            if (efforts_[model.effortFirst + existing] == value->string()) {
              duplicate = true;
              break;
            }
          }

          if (!duplicate) {
            efforts_.pushBack(pool_->intern(value->string()));
            ++model.effortCount;
          }
        }
      }
    }

    models_.pushBack(model);
  }

  ui_->sidebar()->sync();

  char summary[64];
  const int length =
      snprintf(summary, sizeof(summary), "%zu models", models_.length());

  if (loadNotice_.empty()) {
    setStatus(stl::StringView(reinterpret_cast<const u8 *>(summary),
                              static_cast<size_t>(length > 0 ? length : 0)),
              false);
  }
}

void ChatApp::onModelsBody(stl::StringView json) { parseModels(json); }

void ChatApp::onModelsError(stl::StringView message) {
  stl::Buffer text;

  text.append(u8"Model list: ", 12);
  text.append(message.data(), message.length());
  if (loadNotice_.empty()) {
    setStatus(stl::StringView(text), true);
  }
  ui_->sidebar()->setStatus(stl::StringView(text));
}

void ChatApp::onChatReasoning(stl::StringView text) {
  if (streamingMessage_ == nullptr) {
    return;
  }

  store_.appendReasoning(streamingMessage_, text);
}

void ChatApp::onChatContent(stl::StringView text) {
  if (streamingMessage_ == nullptr) {
    return;
  }

  store_.appendContent(streamingMessage_, text);
}

void ChatApp::onChatFinished(stl::StringView finishReason) {
  (void)finishReason;
  finishStreaming(stl::StringView(u8"Done"), false);
}

void ChatApp::onChatError(stl::StringView message) {
  chatFailed_ = true;
  if (streamingMessage_ != nullptr && streamingMessage_->text.empty()) {
    stl::Buffer text;

    text.append(u8"[request failed] ", 17);
    text.append(message.data(), message.length());
    store_.appendContent(streamingMessage_, stl::StringView(text));
  }

  stl::Buffer status;

  status.append(u8"Error: ", 7);
  status.append(message.data(), message.length());
  finishStreaming(stl::StringView(status), true);
}

void ChatApp::finishStreaming(stl::StringView status, bool error) {
  if (!streaming_ && streamingMessage_ == nullptr) {
    return;
  }

  const bool hadMessage = streamingMessage_ != nullptr;

  streaming_ = false;
  streamingMessage_ = nullptr;

  if (ui_ != nullptr) {
    ui_->main()->setStreaming(false);
    ui_->main()->focusInput();

    if (hadMessage) {
      ui_->main()->syncLive(store_);
    }
    setStatus(status, error);
  }

  save();
}

void ChatApp::setStatus(stl::StringView text, bool error) {
  statusText_ = text;
  statusError_ = error;

  if (ui_ != nullptr) {
    ui_->main()->setStatus(statusText_.view(), statusError_);
  }
}

void ChatApp::forceSync() {
  uiRevision_ = 0;
  sync();
}

void ChatApp::save() {
  if (statePath_.empty() || savingBlocked_) {
    return;
  }

  if (!store_.save(statePath_.view())) {
    saveFailed_ = true;
    setStatus(stl::StringView(u8"Could not save chat state"), true);
    return;
  }

  if (saveFailed_) {
    saveFailed_ = false;
    if (statusError_ &&
        statusText_.view() ==
            stl::StringView(u8"Could not save chat state")) {
      if (!loadNotice_.empty()) {
        setStatus(loadNotice_.view(), true);
      } else {
        setStatus(stl::StringView(u8"Ready"), false);
      }
    }
  }
}

void ChatApp::newChat() {
  if (streaming_) {
    stop();
  }

  store_.createChat();
  save();
  forceSync();

  if (ui_ != nullptr) {
    ui_->main()->focusInput();
  }
}

void ChatApp::selectChat(chat::Conversation *conversation) {
  if (conversation == nullptr) {
    return;
  }

  if (streaming_) {
    stop();
  }

  for (u32 i = 0; i < store_.count(); ++i) {
    if (store_.at(i) == conversation) {
      store_.selectChat(i);
      break;
    }
  }

  save();
  forceSync();
}

void ChatApp::deleteChat(chat::Conversation *conversation) {
  if (conversation == nullptr) {
    return;
  }

  if (streaming_) {
    stop();
  }

  for (u32 i = 0; i < store_.count(); ++i) {
    if (store_.at(i) == conversation) {
      store_.deleteChat(i);
      break;
    }
  }

  save();
  forceSync();
}

void ChatApp::openChatMenu(chat::Conversation *conversation,
                           cx::Point anchor) {
  if (ui_ != nullptr) {
    ui_->openChatMenu(conversation, anchor);
  }
}

void ChatApp::selectModel(stl::StringView model) {
  store_.setModel(model);

  // Drop an effort the new model does not offer instead of silently sending
  // an unsupported level; "empty" means the model default.
  if (!store_.reasoningEffort().empty()) {
    u32 first = 0;
    const u32 count = effortsForModel(store_.model(), first);
    bool supported = false;

    for (u32 i = 0; i < count; ++i) {
      if (efforts_[first + i] == store_.reasoningEffort()) {
        supported = true;
        break;
      }
    }

    if (!supported) {
      store_.setReasoningEffort(stl::StringView());
    }
  }

  save();
  forceSync();
}

void ChatApp::selectReasoningEffort(stl::StringView effort) {
  store_.setReasoningEffort(effort);
  save();
  forceSync();
}

stl::StringView ChatApp::reasoningEffort() const noexcept {
  return store_.reasoningEffort();
}

void ChatApp::openModelMenu(cx::Point anchor) {
  if (ui_ != nullptr) {
    ui_->openModelMenu(anchor);
  }
}

void ChatApp::openEffortMenu(cx::Point anchor) {
  if (ui_ != nullptr) {
    ui_->openEffortMenu(anchor);
  }
}

u32 ChatApp::modelCount() const noexcept {
  return static_cast<u32>(models_.length());
}

stl::StringView ChatApp::modelAt(u32 index) const noexcept {
  return index < models_.length() ? models_[index].id : stl::StringView();
}

u32 ChatApp::effortsForModel(stl::StringView model,
                             u32 &first) const noexcept {
  for (size_t i = 0; i < models_.length(); ++i) {
    if (models_[i].id == model) {
      first = models_[i].effortFirst;
      return models_[i].effortCount;
    }
  }

  first = 0;
  return 0;
}

u32 ChatApp::reasoningEffortCount() const noexcept {
  u32 first = 0;
  const u32 count = effortsForModel(store_.model(), first);

  return count > 0 ? count : 3u;
}

stl::StringView ChatApp::reasoningEffortAt(u32 index) const noexcept {
  u32 first = 0;
  const u32 count = effortsForModel(store_.model(), first);

  if (count > 0) {
    return index < count ? efforts_[first + index] : stl::StringView();
  }

  switch (index) {
  case 0:
    return stl::StringView(u8"low");
  case 1:
    return stl::StringView(u8"medium");
  default:
    return stl::StringView(u8"high");
  }
}

bool ChatApp::isActiveChat(
    chat::Conversation const *conversation) const noexcept {
  return conversation != nullptr && store_.activeConversation() == conversation;
}

bool ChatApp::isActiveModel(stl::StringView model) const noexcept {
  return stl::StringView(store_.model()) == model;
}

void ChatApp::toggleSettings() {
  settingsVisible_ = !settingsVisible_;

  if (ui_ != nullptr) {
    ui_->main()->sync(store_, settingsVisible_);
    uiRevision_ = store_.revision();
  }
}

void ChatApp::clearChat() {
  if (streaming_) {
    stop();
  }

  store_.clearMessages(store_.active());
  save();
  forceSync();
}

void ChatApp::submit() {
  if (!canStartReply()) {
    return;
  }

  chatui::ChatMain *main = ui_->main();
  cx::TextArea *input = main != nullptr ? main->input() : nullptr;

  if (input == nullptr) {
    return;
  }

  const cx::StringView text = input->Value();

  if (text.stripSpace().empty()) {
    return;
  }

  store_.addMessage(store_.active(), chat::Role::User, text);
  input->setValue(cx::StringView());
  startReply();
}

bool ChatApp::editMessage(chat::Message *message, stl::StringView text) {
  if (!canStartReply()) {
    return false;
  }

  if (!store_.editMessage(message, text)) {
    return false;
  }

  startReply();
  return true;
}

bool ChatApp::regenerateMessage(chat::Message *message) {
  if (!canStartReply()) {
    return false;
  }

  chat::Message *placeholder = store_.regenerateReply(message);

  if (placeholder == nullptr) {
    return false;
  }

  if (!startReplyFor(placeholder)) {
    store_.removeLastMessage(store_.active());
    return false;
  }
  return true;
}

bool ChatApp::selectMessageVersion(chat::Message *message) {
  if (ui_ == nullptr || streaming_ || chatClient_.active() ||
      chatClient_.pending()) {
    return false;
  }

  if (!store_.selectMessageVersion(message)) {
    return false;
  }

  save();
  forceSync();
  return true;
}

void ChatApp::startReply() {
  if (!canStartReply()) {
    return;
  }

  chat::Message *before = store_.activeConversation() != nullptr &&
                                  !store_.activeConversation()->messages.empty()
                              ? store_.activeConversation()->messages.back()
                              : nullptr;
  chat::Message *placeholder = store_.addMessage(
      store_.active(), chat::Role::Assistant, stl::StringView(u8""));

  if (!startReplyFor(placeholder) && placeholder != nullptr &&
      placeholder != before) {
    // Defensive rollback: startReplyFor has no side effects on refusal, but a
    // placeholder must not survive without a request driving it.
    if (store_.activeConversation() != nullptr &&
        !store_.activeConversation()->messages.empty() &&
        store_.activeConversation()->messages.back() == placeholder) {
      store_.removeLastMessage(store_.active());
    }
  }
}

bool ChatApp::startReplyFor(chat::Message *placeholder) {
  if (!canStartReply() || placeholder == nullptr) {
    return false;
  }

  chatui::ChatMain *main = ui_->main();
  streamingMessage_ = placeholder;
  chatFailed_ = false;

  // Everything the conversation holds before the placeholder, with system
  // turns included in order; the system prompt is a separate request field.
  stl::Vector<chat::WireMessage> wire;
  chat::Conversation const *conversation = store_.activeConversation();

  if (conversation != nullptr) {
    for (size_t i = 0; i + 1 < conversation->messages.length(); ++i) {
      chat::Message const *message = conversation->messages[i];

      if (message->text.empty()) {
        continue;
      }

      wire.pushBack(chat::WireMessage{chat::roleName(message->role),
                                      stl::StringView(message->text)});
    }
  }

  stl::Buffer error;

  if (!chatClient_.start(baseUrl_.view(), store_.model(),
                         store_.systemPrompt(), wire.data(), wire.length(),
                         error, store_.reasoningEffort())) {
    stl::Buffer failure;

    failure.append(u8"[request failed] ", 17);
    failure.append(error.data(), error.length());
    store_.appendContent(streamingMessage_, stl::StringView(failure));
    chatFailed_ = true;
    finishStreaming(stl::StringView(u8"Request failed"), true);
    forceSync();
    return true;
  }

  streaming_ = true;
  main->setStreaming(true);
  setStatus(stl::StringView(u8"Waiting for the first token..."), false);
  save();
  forceSync();
  return true;
}

void ChatApp::stop() {
  if (!streaming_) {
    return;
  }

  // Drain what actually arrived before deciding what Stop means. A response
  // that already completed in the background is not cancelled: its tail and
  // final outcome belong to the user even if this frame had not pumped them.
  (void)pollChatDeltas();

  if (chat::ChatResult const *result = chatClient_.result()) {
    if (result->ok) {
      onChatFinished(result->finishReason);
    } else {
      onChatError(result->error);
    }
    return;
  }

  if (chatClient_.active() || chatClient_.pending()) {
    chatClient_.cancel();
    // cancel() commits the cancellation in the client and drops any pending
    // Future. Drain once more in case bytes reached the sink before the socket
    // was shut down.
    (void)pollChatDeltas();
  }

  bool removedPlaceholder = false;

  if (streamingMessage_ != nullptr && streamingMessage_->text.empty() &&
      streamingMessage_->reasoning.empty()) {
    chat::Conversation *conversation = store_.activeConversation();

    if (conversation != nullptr && !conversation->messages.empty() &&
        conversation->messages.back() == streamingMessage_) {
      store_.removeLastMessage(store_.active());
      streamingMessage_ = nullptr;
      removedPlaceholder = true;
    }
  }

  finishStreaming(stl::StringView(u8"Stopped"), false);

  if (removedPlaceholder) {
    forceSync();
  }
}

void ChatApp::applySettings(stl::StringView title,
                            stl::StringView systemPrompt) {
  store_.renameChat(store_.active(), title);
  store_.setSystemPrompt(systemPrompt);
  settingsVisible_ = false;

  if (ui_ != nullptr) {
    ui_->main()->sync(store_, settingsVisible_);
    uiRevision_ = store_.revision();
  }

  save();
}

void ChatApp::seedDemo() {
  // Demo/screenshot data must never append to a user's chats: clear every
  // conversation first, then work on the fresh store's own chats.
  while (store_.count() > 1) {
    store_.deleteChat(store_.count() - 1);
  }
  store_.deleteChat(0);
  store_.setModel(chat::ChatStore::defaultModel());
  store_.setSystemPrompt(stl::StringView());

  store_.renameChat(0, stl::StringView(u8"TCP vs UDP"));

  store_.addMessage(
      0, chat::Role::User,
      stl::StringView(
          u8"Привет! Объясни в двух абзацах, чем отличается TCP от UDP."));
  chat::Message *answer =
      store_.addMessage(0, chat::Role::Assistant, stl::StringView(u8""));
  store_.appendReasoning(
      answer, stl::StringView(u8"Нужно коротко: надёжность против скорости, "
                              u8"порядок, установка соединения."));
  store_.appendContent(
      answer,
      stl::StringView(
          u8"TCP — это надёжный поток байт: он устанавливает соединение "
          u8"(handshake), подтверждает доставку, сохраняет порядок и повторяет "
          u8"потерянные сегменты. Цена — задержки, служебный трафик и "
          u8"состояние соединения на обоих концах.\n\n"));
  store_.appendContent(
      answer,
      stl::StringView(
          u8"UDP — это датаграммы без гарантий: порядок и доставку никто не "
          u8"обещает, зато нет handshake и повторов. Его берут для DNS, игр, "
          u8"видео и QUIC, где приложение само решает, что делать с потерей."));

  store_.createChat();
  const u32 demoSecond = store_.active();
  store_.renameChat(demoSecond, stl::StringView(u8"План рефакторинга"));
  store_.addMessage(
      demoSecond, chat::Role::User,
      stl::StringView(u8"Предложи план рефакторинга модуля на 1200 строк."));
  chat::Message *answer2 =
      store_.addMessage(demoSecond, chat::Role::Assistant, stl::StringView(u8""));
  store_.appendReasoning(
      answer2,
      stl::StringView(
          u8"Сначала тесты, потом выделение швов, потом перенос кода."));
  store_.appendContent(
      answer2,
      stl::StringView(
          u8"1. Зафиксировать поведение тестами на публичных входах.\n2. "
          u8"Выделить швы: чистые функции, ввод-вывод, состояние.\n3. Вынести "
          u8"слои в отдельные единицы трансляции без смены API.\n4. Удалить "
          u8"мёртвый код и дубли, прогнать тесты после каждого шага."));

  store_.selectChat(0);
  forceSync();
}
} // namespace chatapp
