#include <app/chat/store.h>

// build.py compiles only *_ut.cpp files into the test binary.

#include <std/str/view.h>
#include <std/tst/ut.h>

#include <stdio.h>
#include <stdlib.h>

using namespace stl;

namespace {
// POSIX setenv/unsetenv do not exist in a mingw build; _putenv_s is the
// Windows spelling of the same thing (an empty value removes the variable).
void setEnv(const char *name, const char *value) {
#ifdef _WIN32
  _putenv_s(name, value != nullptr ? value : "");
#else
  if (value != nullptr) {
    setenv(name, value, 1);
  } else {
    unsetenv(name);
  }
#endif
}
} // namespace

STD_TEST_SUITE(ChatStore) {
  STD_TEST(StartsWithOneEmptyChat) {
    chat::ChatStore store;

    STD_INSIST(store.count() == 1);
    STD_INSIST(store.active() == 0);
    STD_INSIST(store.activeConversation() != nullptr);
    STD_INSIST(store.activeConversation()->messages.empty());
    STD_INSIST(StringView(store.model()) == chat::ChatStore::defaultModel());
  }

  STD_TEST(AddsMessagesAndAutoTitle) {
    chat::ChatStore store;
    chat::Message *user = store.addMessage(0, chat::Role::User,
                                           StringView(u8"Hello\nsecond line"));
    chat::Message *assistant =
        store.addMessage(0, chat::Role::Assistant, StringView(u8"Hi"));

    STD_INSIST(user != nullptr);
    STD_INSIST(assistant != nullptr);
    STD_INSIST(store.activeConversation()->messages.length() == 2);
    STD_INSIST(StringView(store.activeConversation()->title) ==
               StringView(u8"Hello"));
    STD_INSIST(StringView(user->text) == StringView(u8"Hello\nsecond line"));
  }

  STD_TEST(StreamingAppendGrowsInPlace) {
    chat::ChatStore store;
    chat::Message *message =
        store.addMessage(0, chat::Role::Assistant, StringView(u8""));

    store.appendContent(message, StringView(u8"Hel"));
    store.appendContent(message, StringView(u8"lo"));
    store.appendReasoning(message, StringView(u8"thinking"));

    STD_INSIST(StringView(message->text) == StringView(u8"Hello"));
    STD_INSIST(StringView(message->reasoning) == StringView(u8"thinking"));
    STD_INSIST(store.activeConversation()->messages.length() == 1);
  }

  // A bubble's label holds a view into the message text, and a streaming answer
  // keeps appending: growth must not free what the view points at, or a frame
  // that paints between the append and the label's re-set reads freed memory.
  STD_TEST(GrowingTextKeepsEarlierViewsReadable) {
    chat::ChatStore store;
    chat::Message *message =
        store.addMessage(0, chat::Role::Assistant, StringView(u8""));

    store.appendContent(message, StringView(u8"first part of the answer"));
    const StringView earlier(message->text);
    const StringView earlierOfEarlier = earlier;

    // Push past the initial capacity so the arena has to move the text.
    for (int i = 0; i < 12; ++i) {
      store.appendContent(message, StringView(u8" and more"));
    }

    STD_INSIST(earlier == earlierOfEarlier);
    STD_INSIST(earlier == StringView(u8"first part of the answer"));
    STD_INSIST(StringView(message->text).startsWith(earlier));
    STD_INSIST(message->text.size() > StringView(u8"first part of the answer").length());
  }

  STD_TEST(CreateAndSelectChats) {
    chat::ChatStore store;
    chat::Conversation *second = store.createChat();

    STD_INSIST(store.count() == 2);
    STD_INSIST(store.active() == 1);
    STD_INSIST(store.activeConversation() == second);

    store.selectChat(0);
    STD_INSIST(store.active() == 0);
  }

  STD_TEST(ClearMessagesKeepsConversationIdentityAfterPoolReset) {
    chat::ChatStore store;
    chat::Conversation *conversation = store.activeConversation();

    store.addMessage(0, chat::Role::User, StringView(u8"old question"));
    chat::Message *answer =
        store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    store.appendContent(answer, StringView(u8" grown while streaming"));

    const u64 identity = conversation->identity;
    const u64 before = conversation->messageRevision;

    store.clearMessages(0);

    // The Conversation object survives because its own pool is separate; only
    // the message pool is dropped, so the stable id/identity stays valid.
    STD_INSIST(store.activeConversation() == conversation);
    STD_INSIST(conversation->identity == identity);
    STD_INSIST(conversation->messageRevision > before);
    STD_INSIST(conversation->messages.empty());
    STD_INSIST(conversation->allMessages.empty());
    STD_INSIST(StringView(conversation->title) == StringView(u8"New chat"));

    chat::Message *fresh =
        store.addMessage(0, chat::Role::User, StringView(u8"fresh question"));
    STD_INSIST(store.activeConversation() == conversation);
    STD_INSIST(conversation->messages.length() == 1);
    STD_INSIST(conversation->messages[0] == fresh);
    STD_INSIST(StringView(fresh->text) == StringView(u8"fresh question"));
  }

  STD_TEST(DeleteChatKeepsStoreUsable) {
    chat::ChatStore store;

    store.createChat();
    store.createChat();
    store.addMessage(2, chat::Role::User, StringView(u8"third"));

    store.deleteChat(2);
    STD_INSIST(store.count() == 2);
    STD_INSIST(store.active() < store.count());

    store.deleteChat(0);
    store.deleteChat(0);
    STD_INSIST(store.count() == 1);
    STD_INSIST(store.active() == 0);
    STD_INSIST(store.activeConversation()->messages.empty());
  }

  STD_TEST(DeletingAConversationBeforeActiveKeepsTheSameAnswer) {
    chat::ChatStore store;

    store.createChat();
    store.createChat();
    store.selectChat(1);
    chat::Conversation *selected = store.activeConversation();

    store.deleteChat(0);
    STD_INSIST(store.count() == 2);
    STD_INSIST(store.active() == 0);
    STD_INSIST(store.activeConversation() == selected);
  }

  STD_TEST(RenameRejectsEmptyTitle) {
    chat::ChatStore store;

    store.renameChat(0, StringView(u8"My chat"));
    STD_INSIST(StringView(store.activeConversation()->title) ==
               StringView(u8"My chat"));

    store.renameChat(0, StringView(u8"   "));
    STD_INSIST(StringView(store.activeConversation()->title) ==
               StringView(u8"New chat"));
  }

  STD_TEST(RevisionTracksStructure) {
    chat::ChatStore store;
    const u64 base = store.revision();

    store.addMessage(0, chat::Role::User, StringView(u8"one"));
    STD_INSIST(store.revision() > base);

    const u64 afterMessage = store.revision();

    store.setModel(StringView(u8"deepseek-v4-pro"));
    STD_INSIST(store.revision() > afterMessage);

    const u64 afterModel = store.revision();

    // Setting the same value is not a change.
    store.setModel(StringView(u8"deepseek-v4-pro"));
    STD_INSIST(store.revision() == afterModel);
  }

  STD_TEST(LastActivityTracksNewestMessage) {
    chat::ChatStore store;
    chat::Conversation *first = store.activeConversation();

    STD_INSIST(first->lastActivity > 0);

    const u64 initial = first->lastActivity;

    store.addMessage(0, chat::Role::User, StringView(u8"one"));
    const u64 afterMessage = first->lastActivity;

    STD_INSIST(afterMessage > initial);

    chat::Conversation *second = store.createChat();

    STD_INSIST(second->lastActivity > afterMessage);

    store.addMessage(0, chat::Role::User, StringView(u8"two in first"));
    STD_INSIST(first->lastActivity > second->lastActivity);
  }

  STD_TEST(SharesTheSuppliedArena) {
    ObjPool::Ref shared = ObjPool::fromMemory();
    const i32 before = shared->refCount();

    {
      chat::ChatStore store(shared.mutPtr());

      STD_INSIST(shared->refCount() == before + 1);
      store.addMessage(0, chat::Role::User, StringView(u8"in shared arena"));
      STD_INSIST(store.activeConversation()->messages.length() == 1);
    }

    STD_INSIST(shared->refCount() == before);
  }

  STD_TEST(SerializesAndLoadsRoundTrip) {
    const stl::StringView path(u8".tmp/store_ut.json");
    chat::ChatStore store;

    store.setModel(StringView(u8"deepseek-v4-pro"));
    store.setReasoningEffort(StringView(u8"high"));
    store.setSystemPrompt(StringView(u8"be terse\nplease"));
    store.addMessage(0, chat::Role::User,
                     StringView(u8"hi \"quoted\" \\ backslash"));
    chat::Message *assistant =
        store.addMessage(0, chat::Role::Assistant, StringView(u8"answer"));
    store.appendReasoning(assistant, StringView(u8"because"));
    store.createChat();
    store.addMessage(1, chat::Role::User, StringView(u8"second chat"));
    store.selectChat(0);
    store.renameChat(0, StringView(u8"first chat"));

    STD_INSIST(store.save(path));

    chat::ChatStore loaded;

    STD_INSIST(loaded.load(path));
    STD_INSIST(StringView(loaded.model()) == StringView(u8"deepseek-v4-pro"));
    STD_INSIST(StringView(loaded.reasoningEffort()) == StringView(u8"high"));
    STD_INSIST(StringView(loaded.systemPrompt()) ==
               StringView(u8"be terse\nplease"));
    STD_INSIST(loaded.count() == 2);
    STD_INSIST(loaded.active() == 0);
    STD_INSIST(StringView(loaded.at(0)->title) == StringView(u8"first chat"));
    STD_INSIST(loaded.at(0)->messages.length() == 2);
    STD_INSIST(StringView(loaded.at(0)->messages[0]->text) ==
               StringView(u8"hi \"quoted\" \\ backslash"));
    STD_INSIST(loaded.at(0)->messages[1]->role == chat::Role::Assistant);
    STD_INSIST(StringView(loaded.at(0)->messages[1]->reasoning) ==
               StringView(u8"because"));
    STD_INSIST(StringView(loaded.at(1)->title) == StringView(u8"second chat"));
    STD_INSIST(loaded.at(0)->lastActivity == store.at(0)->lastActivity);
    STD_INSIST(loaded.at(1)->lastActivity == store.at(1)->lastActivity);
    STD_INSIST(loaded.at(1)->lastActivity > loaded.at(0)->lastActivity);

    remove(".tmp/store_ut.json");
  }

  STD_TEST(EditMessageDropsLaterTurnsAndRejectsInvalidTargets) {
    chat::ChatStore store;
    chat::Message *first =
        store.addMessage(0, chat::Role::User, StringView(u8"first"));
    chat::Message *answer =
        store.addMessage(0, chat::Role::Assistant, StringView(u8"answer"));
    store.addMessage(0, chat::Role::User, StringView(u8"second"));
    store.addMessage(0, chat::Role::Assistant, StringView(u8"later"));

    STD_INSIST(!store.editMessage(answer, StringView(u8"not a user")));
    STD_INSIST(!store.editMessage(first, StringView(u8"   ")));
    STD_INSIST(store.editMessage(first, StringView(u8"edited")));

    STD_INSIST(store.activeConversation()->messages.length() == 1);
    STD_INSIST(StringView(store.activeConversation()->messages[0]->text) ==
               StringView(u8"edited"));
  }

  STD_TEST(BranchVersionsSurviveSaveAndLoad) {
    const stl::StringView path(u8".tmp/store_ut_branches.json");
    chat::ChatStore store;
    chat::Message *first =
        store.addMessage(0, chat::Role::User, StringView(u8"old prompt"));
    store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    store.addMessage(0, chat::Role::User, StringView(u8"follow up"));
    store.addMessage(0, chat::Role::Assistant, StringView(u8"later"));

    STD_INSIST(store.editMessage(first, StringView(u8"edited prompt")));

    chat::Message *edited = store.activeConversation()->messages[0];
    chat::Message *answer =
        store.addMessage(0, chat::Role::Assistant, StringView(u8"new answer"));
    chat::Message *regenerated = store.regenerateReply(answer);

    STD_INSIST(regenerated != nullptr);
    store.appendContent(regenerated, StringView(u8"regenerated answer"));
    STD_INSIST(store.save(path));

    chat::ChatStore loaded;

    STD_INSIST(loaded.load(path));

    chat::Conversation *conversation = loaded.activeConversation();

    STD_INSIST(conversation != nullptr);
    STD_INSIST(conversation->allMessages.length() == 7);
    STD_INSIST(conversation->messages.length() == 2);
    STD_INSIST(StringView(conversation->messages[0]->text) ==
               StringView(u8"edited prompt"));
    STD_INSIST(StringView(conversation->messages[1]->text) ==
               StringView(u8"regenerated answer"));

    chat::MessageVersions answerVersions =
        loaded.versionsOf(conversation->messages[1]);

    STD_INSIST(answerVersions.count == 2);
    STD_INSIST(answerVersions.index == 1);
    STD_INSIST(StringView(answerVersions.previous->text) ==
               StringView(u8"new answer"));

    STD_INSIST(loaded.selectMessageVersion(answerVersions.previous));

    conversation = loaded.activeConversation();
    STD_INSIST(conversation->messages.length() == 2);
    STD_INSIST(StringView(conversation->messages[1]->text) ==
               StringView(u8"new answer"));

    chat::MessageVersions promptVersions =
        loaded.versionsOf(conversation->messages[0]);

    STD_INSIST(promptVersions.count == 2);
    STD_INSIST(promptVersions.index == 1);
    STD_INSIST(StringView(promptVersions.previous->text) ==
               StringView(u8"old prompt"));

    STD_INSIST(loaded.selectMessageVersion(promptVersions.previous));

    conversation = loaded.activeConversation();
    STD_INSIST(conversation->messages.length() == 4);
    STD_INSIST(StringView(conversation->messages[0]->text) ==
               StringView(u8"old prompt"));
    STD_INSIST(StringView(conversation->messages[1]->text) ==
               StringView(u8"old answer"));
    STD_INSIST(StringView(conversation->messages[2]->text) ==
               StringView(u8"follow up"));
    STD_INSIST(StringView(conversation->messages[3]->text) ==
               StringView(u8"later"));

    remove(".tmp/store_ut_branches.json");
  }

  STD_TEST(LoadRejectsOutOfRangeNumbers) {
    const stl::StringView path(u8".tmp/store_ut_out_of_range.json");
    FILE *file = fopen(".tmp/store_ut_out_of_range.json", "wb");

    STD_INSIST(file != nullptr);
    fputs("{\"version\":1,\"model\":\"m\",\"system_prompt\":\"\","
          "\"active\":1e300,\"chats\":[{\"title\":\"a\","
          "\"last_activity\":1e300,\"messages\":[]},{\"title\":\"b\","
          "\"messages\":[]}]}",
          file);
    fclose(file);

    chat::ChatStore store;

    STD_INSIST(store.load(path));
    STD_INSIST(store.active() == 0);
    STD_INSIST(store.count() == 2);
    // Invalid numbers are ignored, not cast into huge wrapped ids.
    STD_INSIST(store.at(0)->lastActivity <= 3);

    remove(".tmp/store_ut_out_of_range.json");
  }

  STD_TEST(SerializesMaxLastActivityWithoutOverflow) {
    chat::ChatStore store;

    store.at(0)->lastActivity = ~0ull;

    stl::Buffer out;

    store.serialize(out);
    STD_INSIST(StringView(out).search(
                   u8"\"last_activity\":18446744073709551615") != nullptr);
  }

  STD_TEST(SaveReplacesExistingFileAndLeavesNoTemp) {
    const stl::StringView path(u8".tmp/store_ut_replace.json");
    FILE *file = fopen(".tmp/store_ut_replace.json", "wb");

    STD_INSIST(file != nullptr);
    fputs("old state", file);
    fclose(file);

    chat::ChatStore store;

    store.setModel(StringView(u8"replacement-model"));
    STD_INSIST(store.save(path));

    FILE *saved = fopen(".tmp/store_ut_replace.json", "rb");

    STD_INSIST(saved != nullptr);
    char bytes[512];
    const size_t got = fread(bytes, 1, sizeof(bytes), saved);

    fclose(saved);
    STD_INSIST(got > 16);
    STD_INSIST(StringView(reinterpret_cast<const u8 *>(bytes), got)
                   .search(u8"replacement-model") != nullptr);
    STD_INSIST(fopen(".tmp/store_ut_replace.json.tmp", "rb") == nullptr);

    remove(".tmp/store_ut_replace.json");
  }

  STD_TEST(LoadMissingFileFails) {
    chat::ChatStore store;

    STD_INSIST(!store.load(StringView(u8".tmp/definitely-missing-state.json")));
    STD_INSIST(store.count() == 1);
  }

  STD_TEST(LoadGarbageFileKeepsDefaults) {
    const stl::StringView path(u8".tmp/store_ut_garbage.json");
    FILE *file = fopen(".tmp/store_ut_garbage.json", "wb");

    STD_INSIST(file != nullptr);
    fputs("not json at all {", file);
    fclose(file);

    chat::ChatStore store;

    STD_INSIST(!store.load(path));
    STD_INSIST(store.count() == 1);
    STD_INSIST(StringView(store.model()) == chat::ChatStore::defaultModel());

    remove(".tmp/store_ut_garbage.json");
  }

  STD_TEST(LoadRejectsDuplicateAndCyclicTrees) {
    const stl::StringView path(u8".tmp/store_ut_bad_tree.json");
    FILE *file = fopen(".tmp/store_ut_bad_tree.json", "wb");

    STD_INSIST(file != nullptr);
    fputs("{\"version\":1,\"model\":\"m\",\"system_prompt\":\"\","
          "\"active\":0,\"chats\":[{\"title\":\"dup\",\"selected_root\":1,"
          "\"messages\":[{\"id\":1,\"parent\":null,\"selected_child\":null,"
          "\"role\":\"user\",\"text\":\"a\"},"
          "{\"id\":1,\"parent\":null,\"selected_child\":null,"
          "\"role\":\"assistant\",\"text\":\"b\"}]},"
          "{\"title\":\"cycle\",\"selected_root\":1,"
          "\"messages\":[{\"id\":1,\"parent\":2,\"selected_child\":2,"
          "\"role\":\"user\",\"text\":\"c\"},"
          "{\"id\":2,\"parent\":1,\"selected_child\":1,"
          "\"role\":\"assistant\",\"text\":\"d\"}]}]}",
          file);
    fclose(file);

    chat::ChatStore store;

    STD_INSIST(store.load(path));
    STD_INSIST(store.count() == 2);
    STD_INSIST(store.at(0)->messages.empty());
    STD_INSIST(store.at(0)->allMessages.empty());
    STD_INSIST(store.at(1)->messages.empty());
    STD_INSIST(store.at(1)->allMessages.empty());

    remove(".tmp/store_ut_bad_tree.json");
  }

  STD_TEST(LoadWithoutLastActivityStillWorks) {
    const stl::StringView path(u8".tmp/store_ut_legacy.json");
    FILE *file = fopen(".tmp/store_ut_legacy.json", "wb");

    STD_INSIST(file != nullptr);
    fputs("{\"version\":1,\"model\":\"m\",\"system_prompt\":\"\","
          "\"active\":0,\"chats\":[{\"title\":\"old\",\"messages\":[]},"
          "{\"title\":\"new\",\"messages\":[]}]}",
          file);
    fclose(file);

    chat::ChatStore store;

    STD_INSIST(store.load(path));
    STD_INSIST(store.count() == 2);
    STD_INSIST(StringView(store.at(0)->title) == StringView(u8"old"));
    STD_INSIST(StringView(store.at(1)->title) == StringView(u8"new"));
    // Missing timestamps fall back to the saved array order: equal activities
    // let the sidebar's stable sort keep old before new.
    STD_INSIST(store.at(1)->lastActivity == store.at(0)->lastActivity);

    remove(".tmp/store_ut_legacy.json");
  }

  STD_TEST(DefaultPathHonoursEnvOverride) {
    const char *previous = getenv("CHAT_STATE_PATH");

    setEnv("CHAT_STATE_PATH", "/tmp/custom/state.json");

    const StringView path(chat::ChatStore::defaultPath());

    STD_INSIST(path == StringView(u8"/tmp/custom/state.json"));

    if (previous != nullptr) {
      setEnv("CHAT_STATE_PATH", previous);
    } else {
      setEnv("CHAT_STATE_PATH", nullptr);
    }
  }
}
