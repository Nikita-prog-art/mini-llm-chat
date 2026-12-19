#pragma once

// The chat controller: owns the document, the two wire clients and the view
// tree, implements the views' AppActions, and turns sink callbacks into store
// mutations plus a view refresh. Nothing here blocks: the host loop calls
// pump() every frame and sync() right after it.

#include <app/chat/llm_client.h>
#include <app/chat/store.h>
#include <app/chat/actions.h>

#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chatui {
class ChatRoot;
}

namespace chatapp {
class ChatApp : public chatui::AppActions,
                private chat::ChatSink,
                private chat::ModelsSink {
public:
  // `pool` is the one arena for the app's document, persistent strings,
  // interned model ids and network fibers; pass the same pool given to
  // `root` so the window and its views share one unit of work. `exec` must
  // outlive the app.
  ChatApp(cx::ViewRoot &root, stl::StringView baseUrl,
          stl::StringView statePath, stl::ObjPool *pool,
          stl::CoroExecutor *exec);
  ~ChatApp() override;

  ChatApp(const ChatApp &) = delete;
  ChatApp &operator=(const ChatApp &) = delete;

  // Builds the view tree and starts the model-list request.
  void build();

  // Points both clients at this object as their sink. The requests themselves
  // run as fibers, so this never blocks and never polls.
  void bind();

  // Brings the view tree in sync with the store; call after bind() and
  // before arranging the frame.
  void sync();

  // True while a request needs frames: the host then schedules a wake-up.
  bool busy() const noexcept;

  chatui::ChatRoot *ui() const noexcept;

  // Synthetic conversations for screenshots and the headless gate. Never
  // touches the file system by itself (the caller decides whether to save).
  void seedDemo();

  stl::StringView statePath() const noexcept;
  stl::StringView baseUrl() const noexcept;
  stl::StringView statusText() const noexcept;
  bool chatRequestActive() const noexcept;
  bool modelsRequestActive() const noexcept;

  // AppActions.
  chat::ChatStore &store() noexcept override;
  cx::ViewRoot &viewRoot() noexcept override;

  void newChat() override;
  void selectChat(chat::Conversation *conversation) override;
  void deleteChat(chat::Conversation *conversation) override;
  void openChatMenu(chat::Conversation *conversation,
                    cx::Point anchor) override;
  void selectModel(stl::StringView model) override;
  void selectReasoningEffort(stl::StringView effort) override;
  stl::StringView reasoningEffort() const noexcept override;
  void openModelMenu(cx::Point anchor) override;
  void openEffortMenu(cx::Point anchor) override;
  u32 modelCount() const noexcept override;
  stl::StringView modelAt(u32 index) const noexcept override;
  u32 reasoningEffortCount() const noexcept override;
  stl::StringView reasoningEffortAt(u32 index) const noexcept override;

  void toggleSettings() override;
  void clearChat() override;

  bool
  isActiveChat(chat::Conversation const *conversation) const noexcept override;
  bool isActiveModel(stl::StringView model) const noexcept override;

  void submit() override;
  void stop() override;

  bool editMessage(chat::Message *message, stl::StringView text) override;
  bool regenerateMessage(chat::Message *message) override;
  bool selectMessageVersion(chat::Message *message) override;

  void applySettings(stl::StringView title,
                     stl::StringView systemPrompt) override;

private:
  // ChatSink.
  void onChatReasoning(stl::StringView text) override;
  void onChatContent(stl::StringView text) override;
  void onChatFinished(stl::StringView finishReason) override;
  void onChatError(stl::StringView message) override;

  // ModelsSink.
  void onModelsBody(stl::StringView json) override;
  void onModelsError(stl::StringView message) override;

  void startModels();
  void parseModels(stl::StringView json);
  void startReply();
  void startReplyFor(chat::Message *placeholder);
  u32 effortsForModel(stl::StringView model, u32 &first) const noexcept;
  void finishStreaming(stl::StringView status, bool error);
  void setStatus(stl::StringView text, bool error);
  void forceSync();
  void save();

  // One arena owns the app's views, document, model ids and persistent
  // strings. If the caller passed a pool, ownedPool_ is empty and pool_
  // borrows it; otherwise ownedPool_ is the private fallback.
  stl::ObjPool::Ref ownedPool_;
  stl::ObjPool *pool_ = nullptr;
  cx::ViewRoot &root_;
  chat::ArenaText baseUrl_{};
  chat::ArenaText statePath_{};
  chat::ArenaText loadNotice_{};
  chat::ArenaText statusText_{};
  bool savingBlocked_ = false;
  chat::ChatStore store_;

  chatui::ChatRoot *ui_ = nullptr;

  chat::ChatClient chatClient_;
  chat::ModelsClient modelsClient_;
  struct ModelOption {
    stl::StringView id{};
    u32 effortFirst = 0;
    u32 effortCount = 0;
  };

  stl::Vector<ModelOption> models_{};
  stl::Vector<stl::StringView> efforts_{};

  chat::Message *streamingMessage_ = nullptr;
  bool statusError_ = false;
  bool streaming_ = false;
  bool settingsVisible_ = false;
  u64 uiRevision_ = 0;
};
} // namespace chatapp
