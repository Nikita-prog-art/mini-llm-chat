#include <app/chat/store.h>

#include <mol/text/text.h>

#include <std/sys/plat.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace chat {

void ArenaText::growTo(u32 needed) {
  if (needed <= capacity_) {
    return;
  }

  u32 next = capacity_ == 0 ? 64u : capacity_;

  while (next < needed) {
    next *= 2u;
  }

  if (pool_ == nullptr) {
    return;
  }

  u8 *block = static_cast<u8 *>(pool_->allocate(next));

  if (size_ != 0) {
    memcpy(block, data_, size_);
  }

  // The old block stays in the arena: a widget may still hold a view of it.
  data_ = block;
  capacity_ = next;
}

void ArenaText::append(const u8 *data, size_t length) {
  if (length == 0) {
    return;
  }

  growTo(size_ + static_cast<u32>(length));

  if (capacity_ - size_ < length) {
    return;
  }

  memcpy(data_ + size_, data, length);
  size_ += static_cast<u32>(length);
}

void ArenaText::assign(stl::StringView text) {
  size_ = 0;
  append(text.data(), text.length());
}

namespace {
// Longest auto title in bytes; the sidebar truncates visually, this keeps
// the save file and the button label bounded.
constexpr u32 titleLimit = 60;

bool isSeparator(u8 byte) noexcept { return byte == u8'/' || byte == u8'\\'; }

// Creates the directory that holds `path`. One level only is not enough
// for a first run ($HOME/.local/share/mini-llm-chat), so every missing
// parent gets a mkdir; failures are ignored because the write below
// reports the real error.
void makeParents(stl::StringView path) noexcept {
  const u32 length = static_cast<u32>(path.length());

  for (u32 i = 1; i < length; ++i) {
    if (!isSeparator(path[i])) {
      continue;
    }

    stl::Buffer prefix;
    prefix.append(path.data(), i);

    const char *zero = "";

    prefix.append(zero, 1);
#ifdef _WIN32
    (void)_mkdir(static_cast<const char *>(prefix.data()));
#else
    (void)mkdir(static_cast<const char *>(prefix.data()), 0755);
#endif
  }
}

// Appends a compile-time literal with its exact length; the JSON writer
// below never hardcodes a length by hand.
void appendLiteral(stl::Buffer &out, const char *literal) noexcept {
  size_t length = 0;

  while (literal[length] != 0) {
    ++length;
  }

  out.append(literal, length);
}

stl::Buffer joined(stl::StringView base, stl::StringView tail) {
  stl::Buffer out;

  out.append(base.data(), base.length());
#ifdef _WIN32
  const char separator = '\\';
#else
  const char separator = '/';
#endif
  out.append(&separator, 1);
  out.append(tail.data(), tail.length());

  return out;
}

bool finiteNumber(double value) noexcept {
  return value == value && value <= 1.7976931348623157e308 &&
         value >= -1.7976931348623157e308;
}

bool isU64Number(double value) noexcept {
  return finiteNumber(value) && value >= 0.0 &&
         value < 18446744073709551616.0;
}

bool isU32Number(double value) noexcept {
  return finiteNumber(value) && value >= 0.0 && value < 4294967296.0;
}
} // namespace

stl::StringView roleName(Role role) noexcept {
  switch (role) {
  case Role::System:
    return stl::StringView(u8"system");
  case Role::User:
    return stl::StringView(u8"user");
  case Role::Assistant:
    return stl::StringView(u8"assistant");
  }

  return stl::StringView(u8"user");
}

Role roleFromName(stl::StringView name) noexcept {
  if (name == stl::StringView(u8"system")) {
    return Role::System;
  }
  if (name == stl::StringView(u8"assistant")) {
    return Role::Assistant;
  }

  return Role::User;
}

stl::StringView ChatStore::defaultModel() noexcept {
  return stl::StringView(u8"deepseek-v4.1-flash");
}

ChatStore::ChatStore() : pool_(stl::ObjPool::fromMemory()) {
  model_ = stl::Buffer(defaultModel());
  ensureChat();
}

ChatStore::~ChatStore() = default;

stl::StringView ChatStore::model() const noexcept {
  return stl::StringView(model_);
}

void ChatStore::setModel(stl::StringView model) {
  if (stl::StringView(model_) == model) {
    return;
  }

  model_ = stl::Buffer(model);
  bump();
}

stl::StringView ChatStore::reasoningEffort() const noexcept {
  return stl::StringView(reasoningEffort_);
}

void ChatStore::setReasoningEffort(stl::StringView effort) {
  if (stl::StringView(reasoningEffort_) == effort) {
    return;
  }

  reasoningEffort_ = stl::Buffer(effort);
  bump();
}

stl::StringView ChatStore::systemPrompt() const noexcept {
  return stl::StringView(systemPrompt_);
}

void ChatStore::setSystemPrompt(stl::StringView text) {
  if (stl::StringView(systemPrompt_) == text) {
    return;
  }

  systemPrompt_ = stl::Buffer(text);
  bump();
}

u32 ChatStore::count() const noexcept {
  return static_cast<u32>(chats_.length());
}

Conversation *ChatStore::at(u32 index) noexcept {
  return index < chats_.length() ? chats_[index] : nullptr;
}

Conversation const *ChatStore::at(u32 index) const noexcept {
  return index < chats_.length() ? chats_[index] : nullptr;
}

u32 ChatStore::active() const noexcept { return active_; }

Conversation *ChatStore::activeConversation() noexcept { return at(active_); }

Conversation const *ChatStore::activeConversation() const noexcept {
  return at(active_);
}

void ChatStore::selectChat(u32 index) {
  if (index >= chats_.length() || index == active_) {
    return;
  }

  active_ = index;
  bump();
}

Conversation *ChatStore::createChatInternal(stl::StringView title) {
  Conversation *conversation = pool_->make<Conversation>();
  conversation->title.bindPool(pool_.mutPtr());

  conversation->title = stl::Buffer(title);
  conversation->lastActivity = ++activity_;

  chats_.pushBack(conversation);

  return conversation;
}

Conversation *ChatStore::createChat() {
  Conversation *conversation =
      createChatInternal(stl::StringView(u8"New chat"));

  active_ = count() - 1;
  bump();

  return conversation;
}

void ChatStore::deleteChat(u32 index) {
  if (index >= chats_.length()) {
    return;
  }

  if (index < active_) {
    --active_;
  }

  for (size_t i = index; i + 1 < chats_.length(); ++i) {
    chats_.mut(i) = chats_[i + 1];
  }
  chats_.popBack();

  if (!chats_.empty() && active_ >= chats_.length()) {
    active_ = static_cast<u32>(chats_.length() - 1);
  }

  ensureChat();
  bump();
}

void ChatStore::renameChat(u32 index, stl::StringView title) {
  Conversation *conversation = at(index);

  if (conversation == nullptr) {
    return;
  }

  stl::StringView trimmed = title.stripSpace();

  if (stl::StringView(conversation->title) == trimmed) {
    return;
  }

  conversation->title =
      stl::Buffer(trimmed.empty() ? stl::StringView(u8"New chat") : trimmed);
  bump();
}

Message *ChatStore::addMessage(u32 chatIndex, Role role, stl::StringView text) {
  Conversation *conversation = at(chatIndex);

  if (conversation == nullptr) {
    return nullptr;
  }

  Message *message = pool_->make<Message>();
  message->text.bindPool(pool_.mutPtr());
  message->reasoning.bindPool(pool_.mutPtr());

  message->role = role;

  if (!text.empty()) {
    message->text.append(text.data(), text.length());
  }

  conversation->messages.pushBack(message);
  conversation->lastActivity = ++activity_;

  if (role == Role::User) {
    autoTitle(chatIndex, text);
  }

  bump();

  return message;
}

Message *ChatStore::appendContent(Message *message, stl::StringView text) {
  if (message == nullptr || text.empty()) {
    return message;
  }

  message->text.append(text.data(), text.length());

  return message;
}

Message *ChatStore::appendReasoning(Message *message, stl::StringView text) {
  if (message == nullptr || text.empty()) {
    return message;
  }

  message->reasoning.append(text.data(), text.length());

  return message;
}

void ChatStore::clearMessages(u32 chatIndex) {
  Conversation *conversation = at(chatIndex);

  if (conversation == nullptr) {
    return;
  }

  conversation->messages.clear();
  conversation->title = stl::Buffer(u8"New chat");
  bump();
}

void ChatStore::removeLastMessage(u32 chatIndex) {
  Conversation *conversation = at(chatIndex);

  if (conversation == nullptr || conversation->messages.empty()) {
    return;
  }

  conversation->messages.popBack();
  bump();
}

bool ChatStore::editMessage(Message *message, stl::StringView text) {
  Conversation *conversation = activeConversation();

  if (conversation == nullptr || message == nullptr) {
    return false;
  }

  size_t index = conversation->messages.length();

  for (size_t i = 0; i < conversation->messages.length(); ++i) {
    if (conversation->messages[i] == message) {
      index = i;
      break;
    }
  }

  if (index >= conversation->messages.length() ||
      message->role != Role::User) {
    return false;
  }

  const stl::StringView trimmed = text.stripSpace();

  if (trimmed.empty()) {
    return false;
  }

  message->text.assign(trimmed);

  while (conversation->messages.length() > index + 1) {
    conversation->messages.popBack();
  }

  conversation->lastActivity = ++activity_;
  bump();

  return true;
}

bool ChatStore::removeAssistantReply(Message *message) {
  Conversation *conversation = activeConversation();

  if (conversation == nullptr || message == nullptr) {
    return false;
  }

  size_t index = conversation->messages.length();

  for (size_t i = 0; i < conversation->messages.length(); ++i) {
    if (conversation->messages[i] == message) {
      index = i;
      break;
    }
  }

  if (index >= conversation->messages.length() || index == 0 ||
      message->role != Role::Assistant ||
      conversation->messages[index - 1]->role != Role::User) {
    return false;
  }

  while (conversation->messages.length() > index) {
    conversation->messages.popBack();
  }

  conversation->lastActivity = ++activity_;
  bump();

  return true;
}

Message *ChatStore::lastMessage(u32 chatIndex) noexcept {
  Conversation *conversation = at(chatIndex);

  if (conversation == nullptr || conversation->messages.empty()) {
    return nullptr;
  }

  return conversation->messages.back();
}

bool ChatStore::autoTitle(u32 chatIndex, stl::StringView text) {
  Conversation *conversation = at(chatIndex);

  // "New chat" is the placeholder every fresh conversation gets; the first
  // user message replaces it. Any other title is a user choice and stays.
  const bool placeholder = conversation != nullptr && (conversation->title.empty() || stl::StringView(conversation->title) == stl::StringView(u8"New chat"));

  if (!placeholder) {
    return false;
  }

  stl::StringView trimmed = text.stripSpace();

  if (trimmed.empty()) {
    return false;
  }

  u32 end = static_cast<u32>(trimmed.length());

  for (u32 i = 0; i < trimmed.length(); ++i) {
    if (trimmed[i] == u8'\n') {
      end = i;
      break;
    }
  }

  if (end > titleLimit) {
    end = titleLimit;
    // Cut on an editing-cluster boundary so the saved title is valid
    // UTF-8 even when the first line is longer than the limit.
    u32 boundary = 0;

    for (u32 next = cx::nextClusterBoundary(trimmed, 0);
         next != 0 && next <= end;
         next = cx::nextClusterBoundary(trimmed, next)) {
      boundary = next;
    }
    end = boundary;
  }

  if (end == 0) {
    return false;
  }

  conversation->title = stl::Buffer(trimmed.prefix(end));
  bump();

  return true;
}

stl::Buffer ChatStore::defaultPath() {
  if (const char *explicitPath = getenv("CHAT_STATE_PATH");
      explicitPath != nullptr && explicitPath[0] != 0) {
    return stl::Buffer(explicitPath);
  }

#ifdef _WIN32
  const char *appData = getenv("APPDATA");

  if (appData != nullptr && appData[0] != 0) {
    return joined(stl::StringView(appData),
                  stl::StringView(u8"mini-llm-chat\\state.json"));
  }

  return stl::Buffer(u8"mini-llm-chat\\state.json");
#else
  const char *dataHome = getenv("XDG_DATA_HOME");

  if (dataHome != nullptr && dataHome[0] != 0) {
    return joined(
        joined(stl::StringView(dataHome), stl::StringView(u8"mini-llm-chat")),
        stl::StringView(u8"state.json"));
  }

  const char *home = getenv("HOME");

  if (home != nullptr && home[0] != 0) {
    stl::Buffer share =
        joined(joined(stl::StringView(home), stl::StringView(u8".local")),
               stl::StringView(u8"share"));

    return joined(
        joined(stl::StringView(share), stl::StringView(u8"mini-llm-chat")),
        stl::StringView(u8"state.json"));
  }

  return stl::Buffer(u8".mini-llm-chat/state.json");
#endif
}

bool ChatStore::load(stl::StringView path) {
  // stl::Buffer has no implicit terminator; cStr() is what makes the path a C
  // string for fopen.
  stl::Buffer pathZ(path);

  pathZ.cStr();

  FILE *file = fopen(reinterpret_cast<const char *>(pathZ.data()), "rb");

  if (file == nullptr) {
    return false;
  }

  stl::Buffer bytes;
  u8 chunk[8192];

  for (;;) {
    const size_t read = fread(chunk, 1, sizeof(chunk), file);

    if (read != 0) {
      bytes.append(chunk, read);
    }
    if (read < sizeof(chunk)) {
      break;
    }
  }

  fclose(file);

  JsonDoc doc(
      stl::StringView(static_cast<const u8 *>(bytes.data()), bytes.used()));

  if (!doc.ok() || doc.root() == nullptr ||
      doc.root()->type() != JsonType::Object) {
    return false;
  }

  JsonNode const *root = doc.root();

  if (JsonNode const *value = root->member(stl::StringView(u8"model"));
      value != nullptr && value->type() == JsonType::String) {
    model_ = stl::Buffer(value->string());
  }

  if (JsonNode const *value =
          root->member(stl::StringView(u8"reasoning_effort"));
      value != nullptr && value->type() == JsonType::String) {
    reasoningEffort_ = stl::Buffer(value->string());
  }

  if (JsonNode const *value = root->member(stl::StringView(u8"system_prompt"));
      value != nullptr && value->type() == JsonType::String) {
    systemPrompt_ = stl::Buffer(value->string());
  }

  // Rebuild the conversation list only when the document has one; a
  // document with an empty (or missing) list keeps the initial chat.
  JsonNode const *chats = root->member(stl::StringView(u8"chats"));

  if (chats != nullptr && chats->type() == JsonType::Array &&
      chats->size() > 0) {
    while (!chats_.empty()) {
      chats_.popBack();
    }

    for (u32 i = 0; i < chats->size(); ++i) {
      JsonNode const *entry = chats->at(i);

      if (entry == nullptr || entry->type() != JsonType::Object) {
        continue;
      }

      stl::StringView title = stl::StringView(u8"New chat");

      if (JsonNode const *value = entry->member(stl::StringView(u8"title"));
          value != nullptr && value->type() == JsonType::String) {
        title = value->string();
      }

      Conversation *conversation = createChatInternal(title);

      if (JsonNode const *activity =
              entry->member(stl::StringView(u8"last_activity"));
          activity != nullptr && activity->type() == JsonType::Number &&
          isU64Number(activity->number())) {
        conversation->lastActivity = static_cast<u64>(activity->number());

        if (conversation->lastActivity > activity_) {
          activity_ = conversation->lastActivity;
        }
      }

      if (JsonNode const *messages =
              entry->member(stl::StringView(u8"messages"));
          messages != nullptr && messages->type() == JsonType::Array) {
        for (u32 m = 0; m < messages->size(); ++m) {
          JsonNode const *item = messages->at(m);

          if (item == nullptr || item->type() != JsonType::Object) {
            continue;
          }

          Message *message = pool_->make<Message>();
          message->text.bindPool(pool_.mutPtr());
          message->reasoning.bindPool(pool_.mutPtr());
          JsonNode const *role = item->member(stl::StringView(u8"role"));
          JsonNode const *textValue = item->member(stl::StringView(u8"text"));
          JsonNode const *reasoningValue =
              item->member(stl::StringView(u8"reasoning"));

          message->role = role != nullptr && role->type() == JsonType::String
                              ? roleFromName(role->string())
                              : Role::User;

          if (textValue != nullptr && textValue->type() == JsonType::String) {
            message->text.append(textValue->string().data(),
                                 textValue->string().length());
          }
          if (reasoningValue != nullptr &&
              reasoningValue->type() == JsonType::String) {
            message->reasoning.append(reasoningValue->string().data(),
                                      reasoningValue->string().length());
          }

          conversation->messages.pushBack(message);
        }
      }
    }
  }

  if (!chats_.empty()) {
    JsonNode const *active = root->member(stl::StringView(u8"active"));

    if (active != nullptr && active->type() == JsonType::Number) {
      const double index = active->number();

      active_ = isU32Number(index) ? static_cast<u32>(index) : 0;

      if (active_ >= chats_.length()) {
        active_ = static_cast<u32>(chats_.length() - 1);
      }
    }
  }

  ensureChat();
  bump();

  return true;
}

void ChatStore::serialize(stl::Buffer &out) const {
  char number[64];

  appendLiteral(out, "{\"version\":1,\"model\":");
  jsonAppendString(out, stl::StringView(model_));
  appendLiteral(out, ",\"reasoning_effort\":");
  jsonAppendString(out, stl::StringView(reasoningEffort_));
  appendLiteral(out, ",\"system_prompt\":");
  jsonAppendString(out, stl::StringView(systemPrompt_));

  const int activeLength =
      snprintf(number, sizeof(number), ",\"active\":%u,\"chats\":[", active_);

  if (activeLength > 0 &&
      static_cast<size_t>(activeLength) < sizeof(number)) {
    out.append(number, static_cast<size_t>(activeLength));
  }

  for (size_t i = 0; i < chats_.length(); ++i) {
    Conversation const *conversation = chats_[i];

    if (i != 0) {
      appendLiteral(out, ",");
    }

    appendLiteral(out, "{\"title\":");
    jsonAppendString(out, stl::StringView(conversation->title));

    const int activityLength = snprintf(
        number, sizeof(number), ",\"last_activity\":%llu",
        static_cast<unsigned long long>(conversation->lastActivity));

    if (activityLength > 0 &&
        static_cast<size_t>(activityLength) < sizeof(number)) {
      out.append(number, static_cast<size_t>(activityLength));
    }
    appendLiteral(out, ",\"messages\":[");

    for (size_t m = 0; m < conversation->messages.length(); ++m) {
      Message const *message = conversation->messages[m];

      if (m != 0) {
        appendLiteral(out, ",");
      }

      appendLiteral(out, "{\"role\":");
      jsonAppendString(out, roleName(message->role));
      appendLiteral(out, ",\"text\":");
      jsonAppendString(out, stl::StringView(message->text));

      if (!message->reasoning.empty()) {
        appendLiteral(out, ",\"reasoning\":");
        jsonAppendString(out, stl::StringView(message->reasoning));
      }

      appendLiteral(out, "}");
    }

    appendLiteral(out, "]}");
  }

  appendLiteral(out, "]}");
}

bool ChatStore::save(stl::StringView path) const {
  stl::Buffer bytes;

  serialize(bytes);

  stl::Buffer pathZ(path);
  stl::Buffer temporary;

  pathZ.cStr();
  temporary.append(path.data(), path.length());
  appendLiteral(temporary, ".tmp");
  temporary.cStr();

  FILE *file = fopen(reinterpret_cast<const char *>(temporary.data()), "wb");

  if (file == nullptr) {
    makeParents(path);
    file = fopen(reinterpret_cast<const char *>(temporary.data()), "wb");

    if (file == nullptr) {
      return false;
    }
  }

  const size_t written = fwrite(bytes.data(), 1, bytes.used(), file);
  bool ok = written == bytes.used();

  if (ok && fflush(file) != 0) {
    ok = false;
  }
  if (ok) {
#ifdef _WIN32
    const int fd = _fileno(file);
#else
    const int fd = fileno(file);
#endif
    if (fd < 0 || stl::stdFsync(fd) != 0) {
      ok = false;
    }
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    remove(reinterpret_cast<const char *>(temporary.data()));
    return false;
  }

#ifdef _WIN32
  // MoveFileEx replaces an existing target as one operation, unlike
  // remove()+rename(), and writes through before returning.
  const bool moved =
      MoveFileExA(reinterpret_cast<const char *>(temporary.data()),
                  reinterpret_cast<const char *>(pathZ.data()),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  // rename() atomically replaces the target; removing it first opens a window
  // where a crash loses the previous state.
  const bool moved =
      rename(reinterpret_cast<const char *>(temporary.data()),
             reinterpret_cast<const char *>(pathZ.data())) == 0;
#endif

  if (!moved) {
    remove(reinterpret_cast<const char *>(temporary.data()));
  }

  return moved;
}

u64 ChatStore::revision() const noexcept { return revision_; }

void ChatStore::touch() noexcept { bump(); }

void ChatStore::ensureChat() {
  if (!chats_.empty()) {
    return;
  }

  createChatInternal(stl::StringView(u8"New chat"));
  active_ = 0;
}

void ChatStore::bump() noexcept { ++revision_; }
} // namespace chat
