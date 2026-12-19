#pragma once

// The chat document: conversations, messages, the selected model and the system
// prompt, plus the JSON persistence format the desktop app saves to disk.
//
// Ownership follows the cxmol/stdwin model in lifetime-sized arenas: the store
// owns the chat list, settings and its small per-chat slots; each live chat
// owns a pool for its title and a message pool for its messages/text, and a
// request owns the pool of its outcome/semaphore. Deleting a chat or clearing
// its messages drops the corresponding pool instead of leaving dead objects in
// the app arena. Text is arena-owned (ArenaText), never borrowed from a view.
//
// The store is UI agnostic: it knows nothing about cxmol, hosts, HTTP or the
// frame loop, so the persistence and streaming paths are unit tested headless.


#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
enum class Role : u8 {
  System = 0,
  User,
  Assistant,
};

stl::StringView roleName(Role role) noexcept;
Role roleFromName(stl::StringView name) noexcept;

// UTF-8 text that grows in a pool. Widgets hold views into a message's text, so
// growth must never free what a view points at: a bigger block is taken from the
// arena and the old one is left to the pool, which turns a reallocation into
// garbage instead of a dangling view. Capacity doubles, so a streaming answer
// allocates O(log n) times and wastes at most one block's worth.
class ArenaText {
public:
  ArenaText() noexcept = default;
  ArenaText(ArenaText const &) = delete;
  ArenaText &operator=(ArenaText const &) = delete;

  void bindPool(stl::ObjPool *pool) noexcept { pool_ = pool; }

  void assign(stl::StringView text);
  void append(stl::StringView text) { append(text.data(), text.length()); }
  void append(const u8 *data, size_t length);

  bool empty() const noexcept { return size_ == 0; }
  u32 size() const noexcept { return size_; }
  stl::StringView view() const noexcept {
    return stl::StringView(data_, static_cast<size_t>(size_));
  }

  operator stl::StringView() const noexcept { return view(); }

  ArenaText &operator=(stl::StringView text) {
    assign(text);

    return *this;
  }

  ArenaText &operator=(stl::Buffer const &text) {
    assign(stl::StringView(text));

    return *this;
  }

private:
  void growTo(u32 needed);

  stl::ObjPool *pool_ = nullptr;
  u8 *data_ = nullptr;
  u32 size_ = 0;
  u32 capacity_ = 0;
};

struct Conversation;

struct Message {
  Role role = Role::User;
  // The answer/input. A streaming assistant message grows it delta by delta
  // while the bubble's label holds a view of it, which is why it grows in the
  // arena (see ArenaText) instead of a reallocating buffer.
  ArenaText text{};
  // Reasoning tokens of a reasoning model, kept apart so the UI can paint them
  // muted or hide them behind a toggle.
  ArenaText reasoning{};
  // Stable id and branch links. Messages are nodes in a tree: `parent` is the
  // preceding turn, `selectedChild` is the child followed by the active path.
  // Siblings under one parent are the alternative versions of a message.
  u64 id = 0;
  Message *parent = nullptr;
  Message *selectedChild = nullptr;

  // Cached sibling-version metadata, maintained when allMessages changes so
  // versionsOf() is O(1) instead of rescanning every message in the chat.
  Conversation const *versionOwner = nullptr;
  u32 versionIndex = 0;
  u32 versionCount = 1;
  Message *versionPrevious = nullptr;
  Message *versionNext = nullptr;
};

struct Conversation {
  ArenaText title{};
  // The active path through the branch tree: what the transcript shows and
  // what a request sends as history.
  stl::Vector<Message *> messages{};
  // Every message ever kept in this conversation, including versions not on the
  // active path, in creation order. Sibling versions are ordered by this list.
  stl::Vector<Message *> allMessages{};
  // The message followed after the parentless root group and the id allocator
  // persisted with the tree.
  Message *selectedRoot = nullptr;
  u64 nextMessageId = 1;
  // Logical clock of the newest activity in this chat (creation or last added
  // message): the sidebar shows chats newest-first. A monotonic counter rather
  // than wall time keeps the order deterministic and independent of clock
  // resolution across platforms; it is persisted so a reload keeps the order.
  u64 lastActivity = 0;

  // Store-local identity and a counter of structural transcript changes. The
  // UI uses them instead of raw pointers to decide whether a reused conversation
  // or message view still matches after a chat is deleted/cleared.
  u64 identity = 0;
  u64 messageRevision = 0;

  // Pool that owns this conversation's messages and their text/reasoning. It
  // is owned by the ChatStore slot and replaced when messages are cleared.
  stl::ObjPool *pool() const noexcept { return pool_; }

private:
  friend class ChatStore;
  stl::ObjPool *pool_ = nullptr;
};

// Sibling versions of one message (all messages sharing the same parent).
struct MessageVersions {
  u32 index = 0;
  u32 count = 1;
  Message *previous = nullptr;
  Message *next = nullptr;
};

class ChatStore {
public:
  // Default model when a fresh store is created (and a fallback when a
  // saved value is missing). safeproxy routes it to the DeepSeek upstream.
  static stl::StringView defaultModel() noexcept;

  // `pool` is the arena that owns the document; nullptr creates a private one
  // (useful in tests). The store shares the app's arena when one is supplied.
  explicit ChatStore(stl::ObjPool *pool = nullptr);
  ~ChatStore();

  ChatStore(const ChatStore &) = delete;
  ChatStore &operator=(const ChatStore &) = delete;

  // ---- settings -------------------------------------------------------
  stl::StringView model() const noexcept;
  void setModel(stl::StringView model);

  // Empty means "model default": no reasoning_effort field is sent.
  stl::StringView reasoningEffort() const noexcept;
  void setReasoningEffort(stl::StringView effort);

  stl::StringView systemPrompt() const noexcept;
  void setSystemPrompt(stl::StringView text);

  // ---- conversations ---------------------------------------------------
  u32 count() const noexcept;
  Conversation *at(u32 index) noexcept;
  Conversation const *at(u32 index) const noexcept;

  u32 active() const noexcept;
  Conversation *activeConversation() noexcept;
  Conversation const *activeConversation() const noexcept;

  void selectChat(u32 index);

  // Appends an empty conversation titled "New chat", selects it and bumps
  // the revision. Never fails while the pool can allocate.
  Conversation *createChat();

  // Removes the conversation at `index` and drops its chat/message pools
  // immediately (the small slot object is recycled). A store always keeps at
  // least one conversation: deleting the last one replaces it with a fresh
  // empty chat.
  void deleteChat(u32 index);

  void renameChat(u32 index, stl::StringView title);

  // ---- messages --------------------------------------------------------
  Message *addMessage(u32 chatIndex, Role role, stl::StringView text);

  // Streaming append: grows the message text/reasoning in place. Does not
  // bump the structural revision (the live view updates from the buffer).
  Message *appendContent(Message *message, stl::StringView text);
  Message *appendReasoning(Message *message, stl::StringView text);

  // Drops every message of a conversation (and its auto title) by dropping
  // and recreating that conversation's message pool.
  void clearMessages(u32 chatIndex);

  // Drops the newest message, used to remove an assistant placeholder that
  // was stopped before it produced any text.
  void removeLastMessage(u32 chatIndex);

  // Branches a user prompt: keeps the old prompt and its whole branch, adds an
  // edited sibling under the same parent and selects it. The caller starts a
  // fresh reply from the edited history. Returns false for a blank edit or a
  // message that is not a user prompt on the active path.
  bool editMessage(Message *message, stl::StringView text);

  // Branches an assistant answer: adds an empty sibling under the same question
  // and selects it, preserving the old answer and its later turns. The caller
  // streams into the returned placeholder.
  Message *regenerateReply(Message *assistant);

  // Sibling version info for the switcher under a message.
  MessageVersions versionsOf(Message const *message) const noexcept;

  // Selects `message` (a sibling under a parent on the active path) and follows
  // its saved selected-child chain, rebuilding the visible path.
  bool selectMessageVersion(Message *message);

  Message *lastMessage(u32 chatIndex) noexcept;

  // Sets the title from the first line of `text` when the conversation has
  // no title yet; returns whether it changed.
  bool autoTitle(u32 chatIndex, stl::StringView text);

  // ---- persistence -----------------------------------------------------
  // $CHAT_STATE_PATH, else $XDG_DATA_HOME/mini-llm-chat/state.json, else
  // $HOME/.local/share/mini-llm-chat/state.json; %APPDATA% on Windows.
  static stl::Buffer defaultPath();

  // Parses a saved document. A missing file, invalid JSON or a document
  // without conversations leaves a fresh single-chat store and returns
  // false; a partially valid document keeps what it could parse.
  bool load(stl::StringView path);

  // Serializes the whole document and writes it atomically (write to
  // "<path>.tmp", then rename). Creates the parent directory when missing.
  bool save(stl::StringView path) const;

  // Serializes without touching the filesystem (tests and diagnostics).
  void serialize(stl::Buffer &out) const;

  // ---- change tracking --------------------------------------------------
  // Structural changes only: chat list, message count, title, model and
  // system prompt. A view synchronizes its tree when this number changes.
  u64 revision() const noexcept;
  void touch() noexcept;

private:
  struct ChatSlot;
  ChatSlot *acquireSlot();
  void releaseSlot(ChatSlot *slot) noexcept;
  Conversation *createChatInternal(stl::StringView title);
  void ensureChat();
  void bump() noexcept;

  stl::ObjPool::Ref pool_;
  stl::Vector<ChatSlot *> chats_{};
  stl::Vector<ChatSlot *> spareSlots_{};
  ArenaText model_{};
  ArenaText reasoningEffort_{};
  ArenaText systemPrompt_{};
  u32 active_ = 0;
  u64 revision_ = 1;
  u64 activity_ = 0;
  u64 conversationIdentity_ = 0;
};
} // namespace chat
