#include <app/chat/app.h>

#include <mol/view/view.h>

#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

#include <stdio.h>

using namespace stl;

namespace {
bool fileContentsEqual(const char *path, StringView expected) {
  FILE *file = fopen(path, "rb");

  if (file == nullptr) {
    return false;
  }

  char bytes[256];
  const size_t got = fread(bytes, 1, sizeof(bytes), file);

  fclose(file);

  return StringView(reinterpret_cast<const u8 *>(bytes), got) == expected;
}
} // namespace

STD_TEST_SUITE(ChatAppState) {
  STD_TEST(CorruptStateIsBackedUpBeforeAnyNewSave) {
    const StringView path(u8".tmp/app_state_corrupt.json");
    const StringView backup(u8".tmp/app_state_corrupt.json.bak");
    const StringView garbage(u8"not json at all {");
    FILE *file = fopen(".tmp/app_state_corrupt.json", "wb");

    STD_INSIST(file != nullptr);
    fwrite(garbage.data(), 1, garbage.length(), file);
    fclose(file);
    remove(".tmp/app_state_corrupt.json.bak");

    cx::ViewRoot root;
    ObjPool::Ref pool = ObjPool::fromMemory();
    Buffer base(u8"http://127.0.0.1:8787/v1");

    {
      chatapp::ChatApp app(root, StringView(base), path, pool.mutPtr(),
                           nullptr);

      STD_INSIST(app.store().count() == 1);
      STD_INSIST(fileContentsEqual(".tmp/app_state_corrupt.json.bak", garbage));
      // The constructor only preserves the file; build()/save() replaces it.
      STD_INSIST(fileContentsEqual(".tmp/app_state_corrupt.json", garbage));
    }

    remove(".tmp/app_state_corrupt.json");
    remove(".tmp/app_state_corrupt.json.bak");
  }

  STD_TEST(SeedDemoClearsExistingChatsInsteadOfTouchingThem) {
    cx::ViewRoot root;
    ObjPool::Ref pool = ObjPool::fromMemory();
    Buffer base(u8"ftp://127.0.0.1/v1");

    chatapp::ChatApp app(root, StringView(base), StringView(), pool.mutPtr(),
                         nullptr);

    app.build();
    app.store().renameChat(0, StringView(u8"User chat"));
    app.store().addMessage(0, chat::Role::User, StringView(u8"keep?"));
    app.store().createChat();
    app.store().renameChat(1, StringView(u8"Second user chat"));
    app.store().addMessage(1, chat::Role::User, StringView(u8"also keep?"));

    app.seedDemo();

    STD_INSIST(app.store().count() == 2);
    STD_INSIST(app.store().active() == 0);
    STD_INSIST(StringView(app.store().at(0)->title) ==
               StringView(u8"TCP vs UDP"));
    STD_INSIST(StringView(app.store().at(1)->title) ==
               StringView(u8"План рефакторинга"));
    STD_INSIST(app.store().at(0)->messages.length() == 2);
    STD_INSIST(app.store().at(1)->messages.length() == 2);
  }

  STD_TEST(EditAndRegenerateStartNewRequests) {
    cx::ViewRoot root;
    ObjPool::Ref pool = ObjPool::fromMemory();
    Buffer base(u8"ftp://127.0.0.1/v1");

    chatapp::ChatApp app(root, StringView(base), StringView(), pool.mutPtr(),
                         nullptr);

    app.build();
    app.store().addMessage(0, chat::Role::User, StringView(u8"old prompt"));
    app.store().addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    app.store().addMessage(0, chat::Role::User, StringView(u8"later prompt"));
    app.store().addMessage(0, chat::Role::Assistant, StringView(u8"later answer"));

    chat::Message *first = app.store().activeConversation()->messages[0];

    STD_INSIST(app.editMessage(first, StringView(u8"edited prompt")));

    chat::Conversation *afterEdit = app.store().activeConversation();

    STD_INSIST(afterEdit->messages.length() == 2);
    STD_INSIST(StringView(afterEdit->messages[0]->text) ==
               StringView(u8"edited prompt"));
    STD_INSIST(afterEdit->messages[1]->role == chat::Role::Assistant);
    STD_INSIST(StringView(afterEdit->messages[1]->text).startsWith(
        StringView(u8"[request failed]")));

    STD_INSIST(app.regenerateMessage(afterEdit->messages[1]));

    chat::Conversation *afterRegenerate = app.store().activeConversation();

    STD_INSIST(afterRegenerate->messages.length() == 2);
    STD_INSIST(StringView(afterRegenerate->messages[0]->text) ==
               StringView(u8"edited prompt"));
    STD_INSIST(afterRegenerate->messages[1]->role == chat::Role::Assistant);
    STD_INSIST(StringView(afterRegenerate->messages[1]->text).startsWith(
        StringView(u8"[request failed]")));

    // The previous answer branch and the original prompt branch are preserved.
    chat::MessageVersions replies =
        app.store().versionsOf(afterRegenerate->messages[1]);

    STD_INSIST(replies.count == 2);
    STD_INSIST(replies.index == 1);
    STD_INSIST(app.selectMessageVersion(replies.previous));

    chat::Conversation *restored = app.store().activeConversation();

    STD_INSIST(restored->messages.length() == 2);
    STD_INSIST(StringView(restored->messages[1]->text).startsWith(
        StringView(u8"[request failed]")));
    STD_INSIST(app.selectMessageVersion(first));
    STD_INSIST(app.store().activeConversation()->messages.length() == 4);
    STD_INSIST(StringView(app.store().activeConversation()->messages[0]->text) ==
               StringView(u8"old prompt"));
  }

  STD_TEST(SaveFailureIsShownInTheStatusLine) {
    const char *blocker = ".tmp/app_state_blocker";
    FILE *file = fopen(blocker, "wb");

    STD_INSIST(file != nullptr);
    fputs("not a directory", file);
    fclose(file);

    cx::ViewRoot root;
    ObjPool::Ref pool = ObjPool::fromMemory();
    Buffer base(u8"ftp://127.0.0.1/v1");
    Buffer path(u8".tmp/app_state_blocker/state.json");

    chatapp::ChatApp app(root, StringView(base), StringView(path),
                         pool.mutPtr(), nullptr);

    app.build();

    STD_INSIST(StringView(app.statusText()) ==
               StringView(u8"Could not save chat state"));
    STD_INSIST(fopen(".tmp/app_state_blocker/state.json.tmp", "rb") == nullptr);

    remove(blocker);
  }
}
