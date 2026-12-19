#include <app/chat/app.h>
#include <app/chat/ui_impl.h>

#include <app/chat/store.h>

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/markdown.h>
#include <mol/bricks/paragraph.h>
#include <mol/bricks/text_area.h>

// build.py compiles only *_ut.cpp files into the test binary.

#include <mol/host/clipboard.h>
#include <mol/view/view.h>

#include <std/str/view.h>
#include <std/tst/ut.h>


using namespace stl;

namespace {
// A stand-in controller: it implements the command surface the tree needs
// and counts the calls, without any network or persistence.
struct FakeActions : chatui::AppActions {
  cx::ViewRoot &root;
  chat::ChatStore &doc;
  u64 submits = 0;
  u64 stops = 0;
  u64 newChats = 0;
  u64 deletes = 0;
  u64 modelPicks = 0;
  u64 effortPicks = 0;
  u64 edits = 0;
  u64 regenerates = 0;
  u64 versionPicks = 0;
  chatui::ChatRoot *ui = nullptr;
  stl::Buffer lastModel{};
  stl::Buffer lastEffort{};
  stl::Buffer lastPrompt{};
  stl::Buffer lastEdit{};
  stl::Vector<stl::StringView> models{};
  stl::Vector<stl::StringView> efforts{};

  FakeActions(cx::ViewRoot &rootRef, chat::ChatStore &storeRef)
      : root(rootRef), doc(storeRef) {}

  chat::ChatStore &store() noexcept override { return doc; }
  cx::ViewRoot &viewRoot() noexcept override { return root; }

  void newChat() override { ++newChats; }
  void selectChat(chat::Conversation *conversation) override {
    for (u32 i = 0; i < doc.count(); ++i) {
      if (doc.at(i) == conversation) {
        doc.selectChat(i);
      }
    }
  }
  void deleteChat(chat::Conversation *conversation) override {
    for (u32 i = 0; i < doc.count(); ++i) {
      if (doc.at(i) == conversation) {
        doc.deleteChat(i);
        ++deletes;
        return;
      }
    }
  }
  void openChatMenu(chat::Conversation *conversation,
                    cx::Point anchor) override {
    if (ui != nullptr) {
      ui->openChatMenu(conversation, anchor);
    }
  }
  void selectModel(stl::StringView model) override {
    doc.setModel(model);
    lastModel = stl::Buffer(model);
    ++modelPicks;
  }
  void selectReasoningEffort(stl::StringView effort) override {
    doc.setReasoningEffort(effort);
    lastEffort = stl::Buffer(effort);
    ++effortPicks;
  }
  stl::StringView reasoningEffort() const noexcept override {
    return doc.reasoningEffort();
  }
  void openModelMenu(cx::Point anchor) override {
    if (ui != nullptr) {
      ui->openModelMenu(anchor);
    }
  }
  void openEffortMenu(cx::Point anchor) override {
    if (ui != nullptr) {
      ui->openEffortMenu(anchor);
    }
  }
  u32 modelCount() const noexcept override {
    return static_cast<u32>(models.length());
  }
  stl::StringView modelAt(u32 index) const noexcept override {
    return index < models.length() ? models[index] : stl::StringView();
  }
  u32 reasoningEffortCount() const noexcept override {
    return static_cast<u32>(efforts.length());
  }
  stl::StringView reasoningEffortAt(u32 index) const noexcept override {
    return index < efforts.length() ? efforts[index] : stl::StringView();
  }

  void toggleSettings() override { settingsOpen = !settingsOpen; }
  void clearChat() override { doc.clearMessages(doc.active()); }
  void submit() override { ++submits; }
  void stop() override { ++stops; }
  void applySettings(stl::StringView title, stl::StringView prompt) override {
    lastPrompt = stl::Buffer(prompt);
    doc.renameChat(doc.active(), title);
  }

  bool
  isActiveChat(chat::Conversation const *conversation) const noexcept override {
    return conversation != nullptr && doc.activeConversation() == conversation;
  }
  bool isActiveModel(stl::StringView model) const noexcept override {
    return stl::StringView(doc.model()) == model;
  }

  bool editMessage(chat::Message *message, stl::StringView text) override {
    if (!doc.editMessage(message, text)) {
      return false;
    }
    lastEdit = stl::Buffer(text);
    ++edits;
    return true;
  }
  bool regenerateMessage(chat::Message *message) override {
    if (doc.regenerateReply(message) == nullptr) {
      return false;
    }
    ++regenerates;
    return true;
  }
  bool selectMessageVersion(chat::Message *message) override {
    if (!doc.selectMessageVersion(message)) {
      return false;
    }
    ++versionPicks;
    return true;
  }

  bool settingsOpen = false;
};

struct Harness {
  cx::ViewRoot root;
  chat::ChatStore store;
  FakeActions actions;
  chatui::ChatRoot *ui = nullptr;

  Harness() : actions(root, store) {
    ui = root.make<chatui::ChatRoot>();
    ui->build(root, &actions);
    actions.ui = ui;
    root.setRoot(ui);
  }

  void sync() {
    ui->sidebar()->sync();
    ui->main()->sync(store, actions.settingsOpen);
  }

  void arrange(cx::f32 width = 1000.0f, cx::f32 height = 700.0f) {
    ui->arrange(cx::Rect{0.0f, 0.0f, width, height});
  }

  void click(cx::View *view) {
    const cx::Rect box = view->windowBounds();
    cx::Event event;

    event.type = cx::EventType::MouseDown;
    event.button = cx::MouseButton::Left;
    event.pos = cx::Point{box.x + box.w * 0.5f, box.y + box.h * 0.5f};

    root.handle(event);
  }

  void key(cx::Key key, cx::Mods mods = cx::Mods::None) {
    cx::Event event;

    event.type = cx::EventType::KeyDown;
    event.key = key;
    event.mods = mods;

    root.handle(event);
  }
};
} // namespace

STD_TEST_SUITE(ChatUi) {
  STD_TEST(LaysOutSidebarAndTranscript) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"Hello"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"Hi there"));
    harness.sync();
    harness.arrange();

    STD_INSIST(harness.ui->sidebar()->childCount() > 2);
    STD_INSIST(harness.ui->main()->messages()->childCount() == 2);
    STD_INSIST(harness.ui->main()->messages()->bounds().w > 500.0f);
    STD_INSIST(harness.ui->sidebar()->bounds().w == chatui::sidebarWidth);
  }

  STD_TEST(StructuralSyncReusesNodesAndHeaderText) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hello"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"world"));
    harness.sync();
    harness.arrange(1000.0f, 700.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *first = static_cast<chatui::MessageView *>(list->child(0));
    auto *second = static_cast<chatui::MessageView *>(list->child(1));
    auto *firstRow = harness.ui->sidebar()->chatRow(0);
    auto *titleLabel = static_cast<cx::Label *>(harness.ui->main()->child(0));

    STD_INSIST(first != nullptr);
    STD_INSIST(second != nullptr);
    STD_INSIST(firstRow != nullptr);
    STD_INSIST(!titleLabel->Text().empty());

    // Another structural change reuses the attached message views and rows.
    harness.store.addMessage(0, chat::Role::User, StringView(u8"again"));
    harness.sync();
    harness.arrange(1000.0f, 700.0f);

    STD_INSIST(list->childCount() == 3);
    STD_INSIST(static_cast<chatui::MessageView *>(list->child(0)) == first);
    STD_INSIST(static_cast<chatui::MessageView *>(list->child(1)) == second);
    STD_INSIST(harness.ui->sidebar()->chatRow(0) == firstRow);

    // Arranging again with the same width must not intern a new title copy.
    const u8 *titleData = titleLabel->Text().data();
    const u32 titleLength = titleLabel->Text().length();

    harness.arrange(1000.0f, 700.0f);
    STD_INSIST(titleLabel->Text().data() == titleData);
    STD_INSIST(titleLabel->Text().length() == titleLength);

    // Switching chats recycles the old bubbles from the spare list.
    harness.store.createChat();
    harness.sync();
    harness.arrange(1000.0f, 700.0f);
    STD_INSIST(list->childCount() == 0);
    STD_INSIST(harness.ui->sidebar()->chatRow(0) == firstRow);

    harness.store.deleteChat(harness.store.active());
    harness.sync();
    harness.arrange(1000.0f, 700.0f);
    STD_INSIST(list->childCount() == 3);
    STD_INSIST(static_cast<chatui::MessageView *>(list->child(0)) == first);
  }

  // The root is the only view that covers the whole window: without its
  // background the header strip stayed transparent, and a reused window canvas
  // showed the previous frame's text through the new one.
  STD_TEST(RootPaintsAnOpaqueBackground) {
    Harness harness;

    harness.sync();
    harness.arrange(1000.0f, 700.0f);

    cx::DrawList list;

    STD_INSIST(harness.root.paint(list));
    STD_INSIST(list.size() > 0);
    STD_INSIST(list.commands()[0].kind == cx::DrawCommandKind::Rect);
    STD_INSIST(list.commands()[0].rect.w == 1000.0f);
    STD_INSIST(list.commands()[0].rect.h == 700.0f);
  }

  // A status change must damage the footer caption only: the window loop keys
  // the damage-preserving present off this, and a whole-window damage would
  // make every token of a stream repaint the full frame.
  STD_TEST(StatusChangeDamagesOnlyTheCaption) {
    Harness harness;

    harness.sync();
    harness.arrange(1180.0f, 800.0f);

    cx::DrawList list;

    STD_INSIST(harness.root.paint(list));

    // The loop consumes the damage after every frame; without it the first
    // frame's whole-window damage would stay in the list forever.
    cx::Damage consumed;

    harness.root.takeDamage(consumed);
    STD_INSIST(harness.root.damage().empty());

    harness.ui->main()->setStatus(StringView(u8"37 models"), false);

    const cx::Damage damage = harness.root.damage();

    STD_INSIST(!damage.empty());

    const cx::Rect bounds = damage.bounds();

    STD_INSIST(bounds.y > 700.0f);
    STD_INSIST(bounds.h < 60.0f);
    STD_INSIST(bounds.w < 1180.0f);
  }

  // ViewRoot::paint emits only damaged subtrees. The window loop clears the
  // canvas and blits it whole, so it invalidates before painting; without that,
  // a status change painted a strip over an otherwise black window.
  STD_TEST(RepaintAfterDamageCoversTheWholeFrame) {
    Harness harness;

    cx::DrawList initial;

    harness.sync();
    harness.arrange(1180.0f, 800.0f);
    STD_INSIST(harness.root.paint(initial));

    harness.ui->main()->setStatus(StringView(u8"Working"), false);

    const auto hasText = [](cx::DrawList const &list, stl::StringView needle) {
      for (size_t i = 0; i < list.size(); ++i) {
        const cx::DrawCommand &command = list.commands()[i];

        if (command.kind == cx::DrawCommandKind::Text &&
            command.text == needle) {
          return true;
        }
      }

      return false;
    };

    cx::DrawList damaged;

    STD_INSIST(harness.root.paint(damaged));
    STD_INSIST(hasText(damaged, StringView(u8"Working")));
    STD_INSIST(!hasText(damaged, StringView(u8"Today")));

    // What the loop does before presenting: force a complete frame.
    harness.root.invalidate();
    harness.arrange(1180.0f, 800.0f);

    cx::DrawList full;

    STD_INSIST(harness.root.paint(full));
    STD_INSIST(hasText(full, StringView(u8"Today")));
    STD_INSIST(full.size() > damaged.size());
  }

  // A value wider than its box is cut with an ellipsis: the title in the
  // header, the model in the composer chip and the status under the composer
  // each fit their own box rather than painting over the next label.
  STD_TEST(HeaderTextFitsItsBox) {
    Harness harness;

    harness.store.setModel(
        StringView(u8"deepseek-v4.1-flash-very-long-preview-name"));
    harness.ui->main()->setStatus(
        StringView(u8"Waiting for the first token from the provider..."),
        false);
    harness.sync();

    const auto findText = [](cx::DrawList const &list, stl::StringView prefix) {
      for (size_t i = 0; i < list.size(); ++i) {
        const cx::DrawCommand &command = list.commands()[i];

        if (command.kind == cx::DrawCommandKind::Text &&
            command.text.startsWith(prefix)) {
          return &command;
        }
      }

      return static_cast<const cx::DrawCommand *>(nullptr);
    };

    harness.arrange(760.0f, 600.0f);

    cx::DrawList narrow;

    STD_INSIST(harness.root.paint(narrow));

    const cx::DrawCommand *model = findText(narrow, StringView(u8"deepseek"));

    STD_INSIST(model != nullptr);
    STD_INSIST(model->clipped);
    STD_INSIST(model->text !=
               StringView(u8"deepseek-v4.1-flash-very-long-preview-name"));
    STD_INSIST(model->text.endsWith(StringView(u8"\xE2\x80\xA6")));

    // Widening the window restores the full model name. The loop invalidates
    // before a full frame; the status text itself did not change.
    harness.arrange(1180.0f, 800.0f);
    harness.root.invalidate();

    cx::DrawList wide;

    STD_INSIST(harness.root.paint(wide));

    const cx::DrawCommand *fullModel = findText(wide, StringView(u8"deepseek"));

    STD_INSIST(fullModel != nullptr);
    STD_INSIST(fullModel->text ==
               StringView(u8"deepseek-v4.1-flash-very-long-preview-name"));
    STD_INSIST(findText(wide, StringView(u8"Waiting")) != nullptr);
  }

  STD_TEST(PaintsWithoutADisplay) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"Hello"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"Line one\nLine two"));
    harness.sync();
    harness.arrange();

    cx::DrawList list;

    STD_INSIST(harness.root.paint(list));
    STD_INSIST(list.size() > 10);
  }

  STD_TEST(NewChatButtonCallsTheController) {
    Harness harness;

    harness.sync();
    harness.arrange();

    harness.click(harness.ui->sidebar()->newChatButton());

    STD_INSIST(harness.actions.newChats == 1);
  }

  STD_TEST(ChatsAreSortedByLastMessage) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"first"));
    harness.store.createChat();
    harness.store.addMessage(1, chat::Role::User, StringView(u8"second"));
    harness.sync();
    harness.arrange();

    chatui::Sidebar *sidebar = harness.ui->sidebar();

    // The newest message is in the second chat, so it takes the top row even
    // though it was created later in the store array.
    STD_INSIST(sidebar->chatRow(0) != nullptr);
    STD_INSIST(sidebar->chatRow(1) != nullptr);
    STD_INSIST(sidebar->chatRow(0)->titleButton()->conversation() ==
               harness.store.at(1));
    STD_INSIST(sidebar->chatRow(1)->titleButton()->conversation() ==
               harness.store.at(0));

    // A new message in the older chat moves it to the top on the next sync.
    harness.store.addMessage(0, chat::Role::User, StringView(u8"again"));
    harness.sync();
    harness.arrange();

    STD_INSIST(sidebar->chatRow(0)->titleButton()->conversation() ==
               harness.store.at(0));
    STD_INSIST(sidebar->chatRow(1)->titleButton()->conversation() ==
               harness.store.at(1));

    // Clicking a row selects that conversation.
    harness.click(sidebar->chatRow(1)->titleButton());

    STD_INSIST(harness.store.active() == 1);
  }

  STD_TEST(EllipsisOpensChatMenuAndMenuDeletesTheConversation) {
    Harness harness;

    harness.store.createChat();
    harness.store.renameChat(1, StringView(u8"Second chat"));
    harness.sync();
    harness.arrange();

    auto *row = harness.ui->sidebar()->chatRow(1);
    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(row != nullptr);
    STD_INSIST(menu != nullptr);

    // The "..." button opens a menu; merely opening it must not delete.
    harness.click(row->deleteButton());
    STD_INSIST(menu->isOpen());
    STD_INSIST(harness.actions.deletes == 0);
    STD_INSIST(harness.store.count() == 2);

    // Clicking outside only dismisses the row menu.
    cx::Button *newChat = harness.ui->sidebar()->newChatButton();
    harness.click(newChat);
    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.actions.newChats == 0);
    STD_INSIST(harness.actions.deletes == 0);
    STD_INSIST(harness.store.count() == 2);

    // The menu's Delete chat item removes the conversation.
    harness.click(row->deleteButton());
    STD_INSIST(menu->isOpen());
    const cx::Rect item = menu->itemBounds(0);
    STD_INSIST(item.w > 0.0f);

    cx::Event click;
    click.type = cx::EventType::MouseDown;
    click.button = cx::MouseButton::Left;
    click.pos = item.center();
    STD_INSIST(harness.root.handle(click));
    click.type = cx::EventType::MouseUp;
    harness.root.handle(click);

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.actions.deletes == 1);
    STD_INSIST(harness.store.count() == 1);
  }

  STD_TEST(ComposerModelPillPicksTheModel) {
    Harness harness;

    harness.actions.models.pushBack(StringView(u8"alpha"));
    harness.actions.models.pushBack(StringView(u8"beta"));
    harness.sync();
    harness.arrange();

    // The old sidebar model panel is gone; selection moved into the pill.
    cx::DrawList full;

    STD_INSIST(harness.root.paint(full));

    for (size_t i = 0; i < full.size(); ++i) {
      if (full.commands()[i].kind == cx::DrawCommandKind::Text &&
          full.commands()[i].text == StringView(u8"Models")) {
        STD_INSIST(false);
      }
    }

    cx::Button *pill = harness.ui->main()->modelPill();

    STD_INSIST(pill != nullptr);
    harness.click(pill);

    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(menu != nullptr && menu->isOpen());
    STD_INSIST(menu->itemBounds(0).w > 0.0f);

    const cx::Rect beta = menu->itemBounds(1);

    STD_INSIST(beta.w > 0.0f);

    cx::Event press;
    press.type = cx::EventType::MouseDown;
    press.button = cx::MouseButton::Left;
    press.pos = beta.center();
    STD_INSIST(harness.root.handle(press));
    press.type = cx::EventType::MouseUp;
    harness.root.handle(press);

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.actions.modelPicks == 1);
    STD_INSIST(StringView(harness.store.model()) == StringView(u8"beta"));
  }

  STD_TEST(ComposerReasoningPillPicksEffortAndDefault) {
    Harness harness;

    harness.actions.efforts.pushBack(StringView(u8"low"));
    harness.actions.efforts.pushBack(StringView(u8"high"));
    harness.sync();
    harness.arrange();

    cx::Button *pill = harness.ui->main()->reasoningPill();

    STD_INSIST(pill != nullptr);
    harness.click(pill);

    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(menu != nullptr && menu->isOpen());
    STD_INSIST(menu->itemBounds(0).w > 0.0f);
    STD_INSIST(menu->itemBounds(2).w > 0.0f);

    const cx::Rect high = menu->itemBounds(2);

    cx::Event press;
    press.type = cx::EventType::MouseDown;
    press.button = cx::MouseButton::Left;
    press.pos = high.center();
    STD_INSIST(harness.root.handle(press));
    press.type = cx::EventType::MouseUp;
    harness.root.handle(press);

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.actions.effortPicks == 1);
    STD_INSIST(StringView(harness.store.reasoningEffort()) ==
               StringView(u8"high"));

    harness.sync();
    harness.arrange();

    cx::DrawList highFrame;

    STD_INSIST(harness.root.paint(highFrame));

    bool highLabel = false;

    for (size_t i = 0; i < highFrame.size(); ++i) {
      if (highFrame.commands()[i].kind == cx::DrawCommandKind::Text &&
          highFrame.commands()[i].text == StringView(u8"Reasoning: high")) {
        highLabel = true;
      }
    }
    STD_INSIST(highLabel);

    // The first item is the model default: selecting it clears the field.
    harness.click(pill);
    const cx::Rect def = menu->itemBounds(0);

    STD_INSIST(def.w > 0.0f);
    press.pos = def.center();
    press.type = cx::EventType::MouseDown;
    STD_INSIST(harness.root.handle(press));
    press.type = cx::EventType::MouseUp;
    harness.root.handle(press);

    STD_INSIST(harness.actions.effortPicks == 2);
    STD_INSIST(harness.store.reasoningEffort().empty());
  }

  STD_TEST(LongModelPickerScrollsWithTheWheel) {
    Harness harness;

    static const char *const names[20] = {
        "m-0",  "m-1",  "m-2",  "m-3",  "m-4",  "m-5",  "m-6",
        "m-7",  "m-8",  "m-9",  "m-10", "m-11", "m-12", "m-13",
        "m-14", "m-15", "m-16", "m-17", "m-18", "m-19"};

    for (u32 i = 0; i < 20; ++i) {
      harness.actions.models.pushBack(StringView(names[i]));
    }
    harness.sync();
    harness.arrange();
    harness.click(harness.ui->main()->modelPill());

    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(menu != nullptr && menu->isOpen());
    STD_INSIST(menu->itemBounds(0).w > 0.0f);
    STD_INSIST(menu->itemBounds(10).w == 0.0f);
    STD_INSIST(menu->itemBounds(19).w == 0.0f);

    cx::Event wheel;
    wheel.type = cx::EventType::Wheel;
    wheel.pos = menu->itemBounds(0).center();
    wheel.wheel.y = -1.0f;
    STD_INSIST(harness.root.handle(wheel));
    STD_INSIST(menu->itemBounds(10).w > 0.0f);

    for (int i = 0; i < 10; ++i) {
      STD_INSIST(harness.root.handle(wheel));
    }
    STD_INSIST(menu->itemBounds(19).w > 0.0f);
  }

  STD_TEST(EnterInTheInputSubmits) {
    Harness harness;

    harness.sync();
    harness.arrange();
    harness.ui->main()->input()->setValue(StringView(u8"hello"));
    harness.ui->main()->focusInput();

    harness.key(cx::Key::Enter);

    STD_INSIST(harness.actions.submits == 1);
  }

  STD_TEST(SendButtonSubmitsAndStopIsWired) {
    Harness harness;

    harness.sync();
    harness.arrange();

    harness.click(harness.ui->main()->sendButton());
    STD_INSIST(harness.actions.submits == 1);

    harness.ui->main()->setStreaming(true);
    STD_INSIST(harness.ui->main()->sendButton()->Label() ==
               StringView(u8"Stop"));

    harness.click(harness.ui->main()->sendButton());
    STD_INSIST(harness.actions.stops == 1);
  }

  STD_TEST(SettingsPaneReplacesTheTranscript) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hi"));
    harness.sync();
    harness.arrange();

    harness.actions.settingsOpen = true;
    harness.ui->main()->sync(harness.store, true);
    harness.arrange();

    STD_INSIST(harness.ui->main()->settings()->bounds().h > 100.0f);
    STD_INSIST(harness.ui->main()->settings()->systemPromptField() != nullptr);

    harness.ui->main()->settings()->systemPromptField()->setValue(
        StringView(u8"be terse"));

    STD_INSIST(harness.ui->main()->settings()->systemPromptField()->Value() ==
               StringView(u8"be terse"));
  }

  STD_TEST(EmptyTranscriptPaintsAHint) {
    Harness harness;

    harness.sync();
    harness.arrange();

    cx::DrawList list;

    STD_INSIST(harness.ui->main()->messages()->childCount() == 0);
    STD_INSIST(harness.root.paint(list));
    STD_INSIST(list.size() > 5);
  }

  STD_TEST(LongTranscriptScrollsToBottom) {
    Harness harness;

    for (u32 i = 0; i < 30; ++i) {
      harness.store.addMessage(0, chat::Role::User,
                               StringView(u8"message that takes a line"));
      harness.store.addMessage(0, chat::Role::Assistant,
                               StringView(u8"answer that takes a line"));
    }
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    const cx::Point offset = harness.ui->main()->messages()->scrollOffset();
    const cx::Point limit = harness.ui->main()->messages()->maxScroll();

    STD_INSIST(limit.y > 0.0f);
    STD_INSIST(offset.y == limit.y);
  }

  STD_TEST(ScrolledTranscriptMovesItsBubbleAndRule) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hello"));
    auto *answer = harness.store.addMessage(
        0, chat::Role::Assistant, StringView(u8"the answer"));
    harness.store.appendReasoning(
        answer,
        StringView(u8"line one\nline two\nline three\nline four\nline five"
                   u8"\nline six\nline seven\nline eight\nline nine\nline ten"
                   u8"\nline eleven\nline twelve\nline thirteen"));
    harness.sync();
    harness.arrange(1000.0f, 300.0f);

    chatui::MessageList *list = harness.ui->main()->messages();

    // Back to the top, where the single user bubble and the Thought rule show.
    list->scrollBy(0.0f, -list->scrollOffset().y);
    harness.root.invalidate();

    const auto findShapes = [](cx::DrawList const &out, cx::Rect &bubble,
                               cx::Rect &rule) {
      bool foundBubble = false;
      bool foundRule = false;

      for (size_t i = 0; i < out.size(); ++i) {
        const cx::DrawCommand &command = out.commands()[i];

        if (command.kind == cx::DrawCommandKind::Round &&
            command.radius == 20.0f &&
            command.rect.x > chatui::sidebarWidth) {
          bubble = command.rect;
          foundBubble = true;
        }
        if (command.kind == cx::DrawCommandKind::Rect &&
            command.rect.w == 1.0f && command.rect.h > 1.0f &&
            command.rect.x > chatui::sidebarWidth) {
          rule = command.rect;
          foundRule = true;
        }
      }

      return foundBubble && foundRule;
    };

    cx::DrawList atTop;

    STD_INSIST(harness.root.paint(atTop));
    STD_INSIST(list->scrollOffset().y == 0.0f);

    cx::Rect bubbleTop{};
    cx::Rect ruleTop{};

    STD_INSIST(findShapes(atTop, bubbleTop, ruleTop));

    // Wheel down: content moves up by 40, so the bubble background and the
    // Thought rule must move with their text instead of staying behind.
    list->scrollBy(0.0f, 40.0f);
    harness.root.invalidate();

    cx::DrawList scrolled;

    STD_INSIST(harness.root.paint(scrolled));

    cx::Rect bubbleMoved{};
    cx::Rect ruleMoved{};

    STD_INSIST(findShapes(scrolled, bubbleMoved, ruleMoved));
    STD_INSIST(bubbleMoved.y == bubbleTop.y - 40.0f);
    STD_INSIST(ruleMoved.y == ruleTop.y - 40.0f);
  }

  STD_TEST(ComposerCaretStaysPaintedInLongInput) {
    Harness harness;

    harness.sync();
    harness.arrange(1000.0f, 700.0f);

    cx::TextArea *input = harness.ui->main()->input();
    const stl::StringView lines =
        StringView(u8"line one\nline two\nline three\nline four\nline five"
                   u8"\nline six\nline seven\nline eight\nline nine\nline ten"
                   u8"\nline eleven\nline twelve\nline thirteen\nline fourteen"
                   u8"\nline fifteen");

    input->setValue(lines);
    harness.ui->main()->focusInput();
    harness.root.invalidate();

    cx::DrawList list;

    STD_INSIST(harness.root.paint(list));

    const cx::Rect caret = input->caretRect();
    const cx::Rect box = input->windowBounds();

    // The field scrolls to its caret and the caret is painted there, not just
    // reported by caretRect().
    STD_INSIST(caret.h > 4.0f);
    STD_INSIST(caret.w == 1.0f);
    STD_INSIST(caret.y >= box.y - 1.0f);
    STD_INSIST(caret.y + caret.h <= box.bottom() + 1.0f);

    bool painted = false;

    for (size_t i = 0; i < list.size(); ++i) {
      const cx::DrawCommand &command = list.commands()[i];

      if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f &&
          command.rect.h > 4.0f &&
          command.rect.x == caret.x && command.rect.y == caret.y) {
        painted = true;
      }
    }

    STD_INSIST(painted);
  }

  STD_TEST(StreamingStaysRawThenRendersMarkdown) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User,
                             StringView(u8"**literal** user"));
    auto *answer = harness.store.addMessage(
        0, chat::Role::Assistant, StringView(u8"**bold** answer"));

    harness.store.appendReasoning(answer, StringView(u8"think **raw**"));

    harness.ui->main()->setStreaming(true);
    harness.sync();
    harness.arrange(1000.0f, 700.0f);

    const auto hasText = [](cx::DrawList const &list, stl::StringView needle) {
      for (size_t i = 0; i < list.size(); ++i) {
        const cx::DrawCommand &command = list.commands()[i];

        if (command.kind == cx::DrawCommandKind::Text &&
            command.text == needle) {
          return true;
        }
      }

      return false;
    };

    cx::DrawList raw;

    harness.root.invalidate();
    STD_INSIST(harness.root.paint(raw));
    STD_INSIST(hasText(raw, StringView(u8"**bold** answer")));
    STD_INSIST(!hasText(raw, StringView(u8"bold")));
    STD_INSIST(hasText(raw, StringView(u8"**literal** user")));
    STD_INSIST(hasText(raw, StringView(u8"think **raw**")));

    // Generation finished: the answer and only the answer is re-rendered.
    harness.ui->main()->setStreaming(false);
    harness.arrange(1000.0f, 700.0f);
    harness.root.invalidate();

    cx::DrawList rich;

    STD_INSIST(harness.root.paint(rich));
    STD_INSIST(hasText(rich, StringView(u8"bold")));
    STD_INSIST(hasText(rich, StringView(u8"answer")));
    STD_INSIST(!hasText(rich, StringView(u8"**bold** answer")));
    STD_INSIST(hasText(rich, StringView(u8"**literal** user")));
    STD_INSIST(hasText(rich, StringView(u8"think **raw**")));
  }

  STD_TEST(ThoughtHeaderCollapsesReasoning) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"question"));
    auto *answer =
        harness.store.addMessage(0, chat::Role::Assistant,
                                 StringView(u8"final answer"));
    harness.store.appendReasoning(answer, StringView(u8"secret reasoning"));
    harness.sync();
    harness.arrange();

    auto *view = static_cast<chatui::MessageView *>(
        harness.ui->main()->messages()->child(1));

    STD_INSIST(view != nullptr);
    STD_INSIST(view->reasoningToggle() != nullptr);
    STD_INSIST(!view->reasoningCollapsed());

    const auto hasText = [](cx::DrawList const &list, stl::StringView needle) {
      for (size_t i = 0; i < list.size(); ++i) {
        const cx::DrawCommand &command = list.commands()[i];

        if (command.kind == cx::DrawCommandKind::Text &&
            command.text == needle) {
          return true;
        }
      }

      return false;
    };
    const cx::f32 expandedHeight = view->bounds().h;

    cx::DrawList open;

    harness.root.invalidate();
    STD_INSIST(harness.root.paint(open));
    STD_INSIST(hasText(open, StringView(u8"secret reasoning")));
    STD_INSIST(hasText(open, StringView(u8"answer")));

    harness.click(view->reasoningToggle());
    harness.arrange();

    STD_INSIST(view->reasoningCollapsed());
    STD_INSIST(view->bounds().h < expandedHeight);

    cx::DrawList closed;

    harness.root.invalidate();
    STD_INSIST(harness.root.paint(closed));
    STD_INSIST(!hasText(closed, StringView(u8"secret reasoning")));
    STD_INSIST(hasText(closed, StringView(u8"answer")));

    harness.click(view->reasoningToggle());
    harness.arrange();

    STD_INSIST(!view->reasoningCollapsed());

    cx::DrawList reopened;

    harness.root.invalidate();
    STD_INSIST(harness.root.paint(reopened));
    STD_INSIST(hasText(reopened, StringView(u8"secret reasoning")));
  }

  STD_TEST(ExpandingThoughtKeepsHeaderInPlace) {
    Harness harness;

    for (u32 i = 0; i < 12; ++i) {
      harness.store.addMessage(0, chat::Role::User,
                               StringView(u8"message that takes a line"));
      harness.store.addMessage(0, chat::Role::Assistant,
                               StringView(u8"answer that takes a line"));
    }

    auto *answer =
        harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"done"));

    harness.store.appendReasoning(
        answer,
        StringView(u8"thought line one thought line two thought line three "
                   u8"thought line four thought line five thought line six"));

    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(
        list->child(list->childCount() - 1));

    STD_INSIST(view != nullptr);
    STD_INSIST(view->reasoningToggle() != nullptr);
    STD_INSIST(list->scrollOffset().y > 0.0f);

    // Collapsing at the bottom clamps the offset to the shorter content; the
    // header can only stay as close as the content allows.
    harness.click(view->reasoningToggle());
    harness.arrange(900.0f, 400.0f);
    STD_INSIST(view->reasoningCollapsed() == true);

    const cx::Point collapsedOffset = list->scrollOffset();
    const cx::Point collapsedToggle =
        view->reasoningToggle()->windowBounds().center();

    cx::Damage stale;

    harness.root.takeDamage(stale);

    // Expanding is the case that used to jump to the end of the block: the
    // offset and the header on screen must stay where the reader left them.
    harness.click(view->reasoningToggle());
    harness.arrange(900.0f, 400.0f);

    STD_INSIST(view->reasoningCollapsed() == false);
    STD_INSIST(list->scrollOffset().y == collapsedOffset.y);
    STD_INSIST(view->reasoningToggle()->windowBounds().center().y ==
               collapsedToggle.y);

    // The frame after the expansion must damage the whole transcript viewport,
    // not just the header, or the presenter leaves stale pixels until the
    // pointer moves.
    const cx::Damage damage = harness.root.damage();
    const cx::Rect viewport = list->windowBounds();

    STD_INSIST(!damage.empty());
    STD_INSIST(damage.bounds().h >= viewport.h - 1.0f);
    STD_INSIST(damage.bounds().w >= viewport.w - 1.0f);

    // A touchpad delivers fractions of a notch: a 10 px step up from the
    // bottom must move the transcript instead of being snapped back by the
    // sticky pin's 12 px at-bottom window.
    cx::Damage consumed;

    harness.root.takeDamage(consumed);
    list->scrollToBottom();
    harness.arrange(900.0f, 400.0f);
    STD_INSIST(list->scrollOffset().y == list->maxScroll().y);

    const cx::Point bottom = list->scrollOffset();

    for (u32 i = 0; i < 4; ++i) {
      cx::Event small;
      small.type = cx::EventType::Wheel;
      small.pos = viewport.center();
      small.wheel = cx::Point{0.0f, 0.25f};
      harness.root.handle(small);
      harness.arrange(900.0f, 400.0f);
      STD_INSIST(list->scrollOffset().y ==
                 bottom.y - 10.0f * static_cast<cx::f32>(i + 1));
    }
  }

  STD_TEST(WheelUpUnsticksTheTranscript) {
    Harness harness;

    for (u32 i = 0; i < 30; ++i) {
      harness.store.addMessage(0, chat::Role::User,
                               StringView(u8"message that takes a line"));
      harness.store.addMessage(0, chat::Role::Assistant,
                               StringView(u8"answer that takes a line"));
    }
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    const cx::Point bottom = list->scrollOffset();
    const cx::Rect box = list->windowBounds();
    cx::Event wheel;

    wheel.type = cx::EventType::Wheel;
    wheel.pos = cx::Point{box.x + box.w * 0.5f, box.y + box.h * 0.5f};
    wheel.wheel = cx::Point{0.0f, 1.0f};
    harness.root.handle(wheel);

    STD_INSIST(list->scrollOffset().y < bottom.y);

    // A later arrange (a streaming update) must not snap the reader back.
    const cx::Point scrolled = list->scrollOffset();

    harness.arrange(900.0f, 400.0f);
    STD_INSIST(list->scrollOffset().y == scrolled.y);

    // Scrolling back to the bottom re-arms the pin.
    wheel.wheel = cx::Point{0.0f, -100.0f};
    harness.root.handle(wheel);

    STD_INSIST(list->scrollOffset().y == list->maxScroll().y);
  }

  STD_TEST(SelectsAndCopiesTranscriptTextAcrossMessages) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"alpha beta"));
    auto *answer = harness.store.addMessage(0, chat::Role::Assistant,
                                            StringView(u8"gamma delta"));
    harness.store.appendReasoning(answer, StringView(u8"thought one"));
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *first = static_cast<chatui::MessageView *>(list->child(0));
    auto *last = static_cast<chatui::MessageView *>(list->child(1));
    cx::Paragraph *firstText = first->textView();
    cx::MarkdownView *markdown = last->markdownView();

    STD_INSIST(firstText != nullptr);
    STD_INSIST(markdown != nullptr);
    STD_INSIST(!list->hasSelection());

    const cx::Rect from = firstText->windowBounds();
    const cx::Rect to = markdown->windowBounds();
    cx::Event event;
    event.type = cx::EventType::MouseDown;
    event.button = cx::MouseButton::Left;
    event.pos = cx::Point{from.x + 1.0f, from.y + 1.0f};
    STD_INSIST(harness.root.handle(event));
    event.type = cx::EventType::MouseMove;
    event.pos = cx::Point{to.x + to.w - 1.0f, to.y + to.h - 1.0f};
    STD_INSIST(harness.root.handle(event));
    event.type = cx::EventType::MouseUp;
    STD_INSIST(harness.root.handle(event));

    STD_INSIST(list->hasSelection());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() ==
               StringView(u8"alpha beta\nthought one\ngamma delta"));

    // Escape clears the highlight.
    harness.key(cx::Key::Escape);
    STD_INSIST(!list->hasSelection());
  }

  STD_TEST(SelectAllCopiesRenderedMarkdownAndRawTex) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(
        0, chat::Role::Assistant,
        StringView(u8"# Title\n\n**bold** and `code`\n\nInline $E=mc^2$ "
                   u8"formula.\n\n$$\\frac{1}{2}$$\n\n```\nline one\nline "
                   u8"two\n```"));
    harness.sync();
    harness.arrange(1000.0f, 800.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(list->child(0));
    cx::MarkdownView *markdown = view->markdownView();

    STD_INSIST(markdown != nullptr);

    // A press on the rendered answer focuses the transcript without selecting.
    const cx::Rect box = markdown->windowBounds();
    cx::Event event;
    event.type = cx::EventType::MouseDown;
    event.button = cx::MouseButton::Left;
    event.pos = cx::Point{box.x + 4.0f, box.y + 4.0f};
    STD_INSIST(harness.root.handle(event));
    event.type = cx::EventType::MouseUp;
    STD_INSIST(harness.root.handle(event));

    harness.key(cx::Key::A, cx::Mods::Ctrl);
    STD_INSIST(list->hasSelection());
    harness.key(cx::Key::C, cx::Mods::Ctrl);

    STD_INSIST(
        harness.root.clipboard().text() ==
        StringView(u8"Title\nbold and code\nInline $E=mc^2$ formula.\n"
                   u8"$$\\frac{1}{2}$$\nline one\nline two"));
  }

  STD_TEST(DoubleClickSelectsWordAndContextMenuCopies) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User,
                             StringView(u8"alpha beta gamma"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(list->child(0));
    cx::Paragraph *text = view->textView();

    STD_INSIST(text != nullptr);

    const cx::Rect box = text->windowBounds();
    // "beta" starts after "alpha " (6 stub glyphs of 8 px).
    const cx::Point wordPoint{box.x + 6.0f * 8.0f + 8.0f, box.y + 5.0f};

    const auto mouse = [&](cx::EventType type, cx::MouseButton button,
                           cx::Point point) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = point;
      return harness.root.handle(event);
    };

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, wordPoint);
    STD_INSIST(!list->hasSelection());

    // The second press within the double-click window selects the word.
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, wordPoint);
    STD_INSIST(list->hasSelection());

    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"beta"));

    // Right-click opens the context menu over the transcript.
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, wordPoint);

    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(menu != nullptr);
    STD_INSIST(menu->isOpen());

    harness.root.clipboard().set(StringView());

    const cx::Rect copyItem = menu->itemBounds(0);
    STD_INSIST(copyItem.w > 0.0f);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     copyItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, copyItem.center());

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"beta"));
    STD_INSIST(list->hasSelection());

    // The menu also works without a selection: Select all and Clear remain.
    harness.key(cx::Key::Escape);
    STD_INSIST(!list->hasSelection());

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, wordPoint);
    STD_INSIST(menu->isOpen());

    const cx::Rect selectAllItem = menu->itemBounds(1);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     selectAllItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
          selectAllItem.center());
    STD_INSIST(!menu->isOpen());
    STD_INSIST(list->hasSelection());

    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"alpha beta gamma"));

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, wordPoint);
    STD_INSIST(menu->isOpen());

    const cx::Rect clearItem = menu->itemBounds(2);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     clearItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, clearItem.center());
    STD_INSIST(!menu->isOpen());
    STD_INSIST(!list->hasSelection());
  }

  STD_TEST(ClickOutsideContextMenuOnlyDismissesIt) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hello there"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageView *view =
        static_cast<chatui::MessageView *>(
            harness.ui->main()->messages()->child(0));
    const cx::Rect box = view->textView()->windowBounds();
    const cx::Point point{box.x + 8.0f, box.y + 5.0f};

    const auto mouse = [&](cx::EventType type, cx::MouseButton button,
                           cx::Point at) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = at;
      return harness.root.handle(event);
    };

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right, point));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, point);

    chatui::ContextMenu *menu = harness.ui->contextMenu();

    STD_INSIST(menu->isOpen());

    // A click on the sidebar button behind the overlay only closes the menu.
    cx::Button *newChat = harness.ui->sidebar()->newChatButton();
    const cx::Rect button = newChat->windowBounds();
    const cx::Point outside{button.x + button.w * 0.5f,
                            button.y + button.h * 0.5f};

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left, outside));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, outside);

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.actions.newChats == 0);
  }

  STD_TEST(SettingsClearReloadsFields) {
    Harness harness;

    harness.store.renameChat(0, StringView(u8"Old title"));
    harness.store.setSystemPrompt(StringView(u8"keep this prompt"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    harness.actions.settingsOpen = true;
    harness.ui->main()->sync(harness.store, true);
    harness.arrange(900.0f, 400.0f);

    chatui::SettingsPane *settings = harness.ui->main()->settings();

    STD_INSIST(StringView(settings->titleField()->Value()) ==
               StringView(u8"Old title"));

    harness.click(settings->clearButton());

    STD_INSIST(StringView(settings->titleField()->Value()) ==
               StringView(u8"New chat"));
    STD_INSIST(StringView(settings->systemPromptField()->Value()) ==
               StringView(u8"keep this prompt"));
  }

  STD_TEST(TripleClickSelectsTheParagraph) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User,
                             StringView(u8"alpha beta\ngamma delta"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(list->child(0));
    cx::Paragraph *text = view->textView();

    STD_INSIST(text != nullptr);

    const cx::Rect box = text->windowBounds();
    const cx::Point linePoint{box.x + 6.0f * 8.0f + 8.0f, box.y + 5.0f};
    cx::Event event;

    for (u32 click = 0; click < 3; ++click) {
      event = cx::Event{};
      event.type = cx::EventType::MouseDown;
      event.button = cx::MouseButton::Left;
      event.pos = linePoint;
      STD_INSIST(harness.root.handle(event));

      event = cx::Event{};
      event.type = cx::EventType::MouseUp;
      event.button = cx::MouseButton::Left;
      event.pos = linePoint;
      harness.root.handle(event);
    }

    STD_INSIST(list->hasSelection());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"alpha beta"));
  }

  STD_TEST(InputContextMenuCutsCopiesPastesAndSelectsAll) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.sync();
    harness.arrange(900.0f, 400.0f);

    cx::TextArea *input = harness.ui->main()->input();
    input->setValue(StringView(u8"hello"));
    harness.ui->main()->focusInput();
    harness.arrange(900.0f, 400.0f);

    chatui::ContextMenu *menu = harness.ui->contextMenu();
    STD_INSIST(menu != nullptr);

    const cx::Rect box = input->windowBounds();
    const cx::Point point{box.x + box.w * 0.5f, box.y + box.h * 0.5f};

    const auto mouse = [&](cx::EventType type, cx::MouseButton button,
                           cx::Point at) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = at;
      return harness.root.handle(event);
    };

    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right, point));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, point);
    STD_INSIST(menu->isOpen());

    const cx::Rect selectAllItem = menu->itemBounds(3);
    STD_INSIST(selectAllItem.w > 0.0f);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     selectAllItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
          selectAllItem.center());
    STD_INSIST(!menu->isOpen());
    STD_INSIST(input->hasSelection());

    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"hello"));

    // Cut from the input menu copies and deletes the selection.
    harness.root.clipboard().set(StringView());
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right, point));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, point);
    STD_INSIST(menu->isOpen());

    const cx::Rect cutItem = menu->itemBounds(0);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     cutItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, cutItem.center());
    STD_INSIST(!menu->isOpen());
    STD_INSIST(input->Value().empty());
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"hello"));

    // Paste from the input menu inserts the clipboard back.
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Right, point));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Right, point);
    STD_INSIST(menu->isOpen());

    const cx::Rect pasteItem = menu->itemBounds(2);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     pasteItem.center()));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, pasteItem.center());
    STD_INSIST(!menu->isOpen());
    STD_INSIST(input->Value() == StringView(u8"hello"));
  }

  STD_TEST(ShiftEnterGrowingComposerDamagesTheMainPane) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hello"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"a long enough answer to fill the page"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    cx::TextArea *input = harness.ui->main()->input();
    input->setValue(StringView(
        u8"line one\nline two\nline three\nline four\nline five"));
    harness.ui->main()->focusInput();
    harness.arrange(900.0f, 400.0f);

    cx::DrawList frame;
    STD_INSIST(harness.root.paint(frame));

    cx::Damage consumed;
    harness.root.takeDamage(consumed);

    const cx::f32 oldHeight = input->windowBounds().h;

    harness.key(cx::Key::Enter, cx::Mods::Shift);
    harness.arrange(900.0f, 400.0f);

    const cx::f32 newHeight = input->windowBounds().h;

    STD_INSIST(newHeight > oldHeight);

    const cx::Damage damage = harness.root.damage();
    const cx::Rect main = harness.ui->main()->windowBounds();

    STD_INSIST(!damage.empty());
    STD_INSIST(damage.bounds().w >= main.w - 1.0f);
    STD_INSIST(damage.bounds().h >= main.h - 1.0f);
  }

  STD_TEST(MultiClickSelectionExtendsByDragging) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User,
                             StringView(u8"alpha beta gamma"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(list->child(0));
    cx::Rect box = view->textView()->windowBounds();

    const cx::Point wordPoint{box.x + 6.0f * 8.0f + 8.0f, box.y + 5.0f};
    const cx::Point leftPoint{box.x + 1.0f, box.y + 5.0f};

    const auto mouse = [&](cx::EventType type, cx::MouseButton button,
                           cx::Point point) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = point;
      return harness.root.handle(event);
    };

    // Double-click, keep the button held, drag left: the word stays selected
    // and the drag extends from its left edge.
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     wordPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, wordPoint);
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     wordPoint));
    STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                     leftPoint));
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"alpha beta"));

    // Moving back inside the word must not cut the word's base selection.
    STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                     wordPoint));
    harness.root.clipboard().set(cx::StringView());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"beta"));

    STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                     leftPoint));
    mouse(cx::EventType::MouseUp, cx::MouseButton::Left, leftPoint);

    harness.root.clipboard().set(cx::StringView());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"alpha beta"));

    // Triple-click on the second paragraph and drag to the start of the first:
    // the paragraph stays selected and the drag extends up to the pointer.
    Harness second;
    second.store.addMessage(0, chat::Role::User,
                            StringView(u8"alpha beta\ngamma delta"));
    second.sync();
    second.arrange(900.0f, 400.0f);

    chatui::MessageList *secondList = second.ui->main()->messages();
    auto *secondView = static_cast<chatui::MessageView *>(secondList->child(0));
    box = secondView->textView()->windowBounds();

    const cx::Point secondLine{box.x + 10.0f * 8.0f + 4.0f, box.y + 21.0f};
    const cx::Point firstLineStart{box.x + 1.0f, box.y + 5.0f};

    const auto secondMouse = [&](cx::EventType type, cx::MouseButton button,
                                 cx::Point point) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = point;
      return second.root.handle(event);
    };

    for (u32 click = 0; click < 2; ++click) {
      secondMouse(cx::EventType::MouseDown, cx::MouseButton::Left, secondLine);
      secondMouse(cx::EventType::MouseUp, cx::MouseButton::Left, secondLine);
    }
    STD_INSIST(secondMouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                           secondLine));
    STD_INSIST(secondMouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                           firstLineStart));
    second.root.clipboard().set(cx::StringView());
    second.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(second.root.clipboard().text() ==
               StringView(u8"alpha beta\ngamma delta"));

    // Back inside the base paragraph, the whole paragraph stays selected.
    STD_INSIST(secondMouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                           secondLine));
    second.root.clipboard().set(cx::StringView());
    second.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(second.root.clipboard().text() == StringView(u8"gamma delta"));

    STD_INSIST(secondMouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                           firstLineStart));
    secondMouse(cx::EventType::MouseUp, cx::MouseButton::Left, firstLineStart);

    second.root.clipboard().set(cx::StringView());
    second.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(second.root.clipboard().text() ==
               StringView(u8"alpha beta\ngamma delta"));
  }

  STD_TEST(UnchangedLiveRefreshDoesNotDirtyTheTree) {
    Harness harness;

    chat::Message *live = harness.store.addMessage(
        0, chat::Role::Assistant, StringView(u8"partial"));
    chatui::MessageList *list = harness.ui->main()->messages();

    list->setStreaming(true);
    harness.sync();
    harness.arrange(900.0f, 500.0f);

    list->updateLive(StringView(live->text), StringView(live->reasoning));

    const u64 changed = harness.root.changedCount();

    // The interactive loop calls syncLive every pass; an identical snapshot
    // must be a no-op so the loop can park and the request fiber can run.
    list->updateLive(StringView(live->text), StringView(live->reasoning));
    STD_INSIST(harness.root.changedCount() == changed);

    harness.store.appendContent(live, StringView(u8" more"));
    list->updateLive(StringView(live->text), StringView(live->reasoning));
    STD_INSIST(harness.root.changedCount() > changed);
  }

  STD_TEST(OldUserSelectionSurvivesStreamingUpdates) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"old user prompt"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    chat::Message *live = harness.store.addMessage(
        0, chat::Role::Assistant, StringView(u8"partial answer"));

    chatui::MessageList *list = harness.ui->main()->messages();

    list->setStreaming(true);
    harness.sync();
    harness.arrange(900.0f, 500.0f);

    auto drag = [&](cx::Paragraph *text) {
      const cx::Rect box = text->windowBounds();
      cx::Event event;
      event.type = cx::EventType::MouseDown;
      event.button = cx::MouseButton::Left;
      event.pos = cx::Point{box.x + 2.0f, box.y + 2.0f};
      STD_INSIST(harness.root.handle(event));
      event.type = cx::EventType::MouseMove;
      event.pos = cx::Point{box.x + box.w - 2.0f, box.y + 2.0f};
      STD_INSIST(harness.root.handle(event));
      event.type = cx::EventType::MouseUp;
      STD_INSIST(harness.root.handle(event));
    };

    auto *oldUser = static_cast<chatui::MessageView *>(list->child(0));
    drag(oldUser->textView());
    STD_INSIST(list->hasSelection());

    // Streaming tokens update the live answer without a structural revision;
    // the selection in the older user message must remain intact and copyable.
    harness.store.appendContent(live, StringView(u8" more"));
    list->updateLive(StringView(live->text), StringView(live->reasoning));
    harness.arrange(900.0f, 500.0f);

    STD_INSIST(list->hasSelection());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"old user prompt"));

    // A selection inside the streaming answer itself is still cleared when its
    // content changes.
    list->clearSelection();
    auto *liveView = static_cast<chatui::MessageView *>(
        list->child(list->childCount() - 1));
    drag(liveView->textView());
    STD_INSIST(list->hasSelection());
    harness.store.appendContent(live, StringView(u8" changed"));
    list->updateLive(StringView(live->text), StringView(live->reasoning));
    STD_INSIST(!list->hasSelection());

    // Finishing switches the live bubble to markdown; an older user selection
    // still survives both that and the following layout pass.
    drag(oldUser->textView());
    STD_INSIST(list->hasSelection());
    list->setStreaming(false);
    harness.arrange(900.0f, 500.0f);
    STD_INSIST(list->hasSelection());
    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"old user prompt"));
  }

  STD_TEST(AssistantCopyButtonCopiesRawMarkdownBelowTheAnswer) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"question"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"# Title\n\n**bold** answer"));
    harness.sync();
    harness.arrange(900.0f, 500.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *userView = static_cast<chatui::MessageView *>(list->child(0));
    auto *answerView = static_cast<chatui::MessageView *>(list->child(1));

    STD_INSIST(userView->copyButton() != nullptr);
    STD_INSIST(answerView->copyButton() != nullptr);
    STD_INSIST(userView->copyButtonVisible());
    STD_INSIST(answerView->copyButtonVisible());
    STD_INSIST(userView->editButtonVisible());
    STD_INSIST(answerView->regenerateButtonVisible());

    const cx::Rect answer = answerView->markdownView()->windowBounds();
    const cx::Rect button = answerView->copyButton()->windowBounds();

    STD_INSIST(button.w > 0.0f && button.h > 0.0f);
    STD_INSIST(button.y >= answer.y + answer.h);

    STD_INSIST(answerView->copyButton()->Label() == StringView(u8"Copy"));

    harness.click(answerView->copyButton());
    STD_INSIST(harness.root.clipboard().text() ==
               StringView(u8"# Title\n\n**bold** answer"));

    auto *copyButton =
        static_cast<chatui::CopyAnswerButton *>(answerView->copyButton());
    STD_INSIST(copyButton->copied());

    cx::DrawList copyList;

    copyButton->paint(copyList);

    bool checkDrawn = false;

    for (size_t i = 0; i < copyList.size(); ++i) {
      if (copyList.commands()[i].kind == cx::DrawCommandKind::Text &&
          copyList.commands()[i].text == StringView(u8"\xE2\x9C\x93")) {
        checkDrawn = true;
      }
    }
    STD_INSIST(checkDrawn);

    // While an answer is still streaming there is no copy action yet; finishing
    // switches the live bubble to Markdown and reveals it.
    Harness live;
    live.store.addMessage(0, chat::Role::User, StringView(u8"question"));
    live.store.addMessage(0, chat::Role::Assistant, StringView(u8"partial"));
    live.sync();

    chatui::MessageList *liveList = live.ui->main()->messages();

    liveList->setStreaming(true);
    live.sync();
    live.arrange(900.0f, 500.0f);

    auto *liveView = static_cast<chatui::MessageView *>(
        liveList->child(liveList->childCount() - 1));

    STD_INSIST(!liveView->copyButtonVisible());
    STD_INSIST(!liveView->regenerateButtonVisible());
    STD_INSIST(liveView->copyButton()->windowBounds().w == 0.0f);

    liveList->setStreaming(false);
    live.sync();
    live.arrange(900.0f, 500.0f);
    STD_INSIST(liveView->copyButtonVisible());
    STD_INSIST(liveView->regenerateButtonVisible());
    STD_INSIST(liveView->copyButton()->windowBounds().w > 0.0f);
  }

  STD_TEST(UserCopyButtonCopiesThePrompt) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"copy this prompt"));
    harness.sync();
    harness.arrange(900.0f, 500.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *userView = static_cast<chatui::MessageView *>(list->child(0));

    STD_INSIST(userView->copyButton() != nullptr);
    STD_INSIST(userView->copyButtonVisible());
    STD_INSIST(userView->editButton() != nullptr);
    STD_INSIST(userView->editButtonVisible());
    STD_INSIST(userView->copyButton()->Label() == StringView(u8"Copy"));
    STD_INSIST(userView->copyButton()->windowBounds().w > 0.0f);
    STD_INSIST(userView->editButton()->windowBounds().w > 0.0f);

    harness.click(userView->copyButton());
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"copy this prompt"));

    auto *copyButton =
        static_cast<chatui::CopyAnswerButton *>(userView->copyButton());
    STD_INSIST(copyButton->copied());
  }

  STD_TEST(EditsAnOldPromptAndDropsTheTurnsAfterIt) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"first prompt"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    harness.store.addMessage(0, chat::Role::User, StringView(u8"second prompt"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"second answer"));
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *first = static_cast<chatui::MessageView *>(list->child(0));

    STD_INSIST(first->editButton() != nullptr);
    harness.click(first->editButton());
    STD_INSIST(first->isEditing());
    STD_INSIST(!first->copyButtonVisible());
    STD_INSIST(!first->editButtonVisible());
    STD_INSIST(first->editor() != nullptr);
    STD_INSIST(first->editor()->Value() == StringView(u8"first prompt"));

    harness.arrange(900.0f, 600.0f);

    first->editor()->setValue(StringView(u8"edited prompt"));
    harness.click(first->saveEditButton());

    STD_INSIST(harness.actions.edits == 1);
    STD_INSIST(StringView(harness.actions.lastEdit) ==
               StringView(u8"edited prompt"));
    STD_INSIST(!first->isEditing());
    STD_INSIST(harness.store.activeConversation()->messages.length() == 1);
    STD_INSIST(StringView(harness.store.activeConversation()->messages[0]->text) ==
               StringView(u8"edited prompt"));

    harness.sync();
    harness.arrange(900.0f, 600.0f);
    STD_INSIST(list->childCount() == 1);

    // Cancel leaves the prompt untouched; a blank draft cannot be sent.
    harness.click(first->editButton());
    harness.arrange(900.0f, 600.0f);
    first->editor()->setValue(StringView(u8"discard me"));
    harness.click(first->cancelEditButton());
    STD_INSIST(!first->isEditing());
    STD_INSIST(harness.actions.edits == 1);
    STD_INSIST(StringView(harness.store.activeConversation()->messages[0]->text) ==
               StringView(u8"edited prompt"));

    harness.arrange(900.0f, 600.0f);
    harness.click(first->editButton());
    harness.arrange(900.0f, 600.0f);
    first->editor()->setValue(StringView(u8"   "));
    harness.click(first->saveEditButton());
    STD_INSIST(first->isEditing());
    STD_INSIST(harness.actions.edits == 1);
    harness.click(first->cancelEditButton());
  }

  STD_TEST(RegeneratesAnAssistantAnswerFromItsQuestion) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"question"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    harness.store.addMessage(0, chat::Role::User, StringView(u8"follow up"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"later"));
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *answer = static_cast<chatui::MessageView *>(list->child(1));

    STD_INSIST(answer->regenerateButton() != nullptr);
    STD_INSIST(answer->regenerateButtonVisible());
    STD_INSIST(answer->regenerateButton()->Label() == StringView(u8"Regenerate"));
    STD_INSIST(answer->regenerateButton()->windowBounds().w > 0.0f);

    harness.click(answer->regenerateButton());

    STD_INSIST(harness.actions.regenerates == 1);
    // The old answer stays archived; the new empty answer is a sibling under
    // the same question and is the active path.
    chat::Conversation *conversation = harness.store.activeConversation();

    STD_INSIST(conversation->allMessages.length() == 5);
    STD_INSIST(conversation->messages.length() == 2);
    STD_INSIST(conversation->messages[0]->role == chat::Role::User);
    STD_INSIST(conversation->messages[1]->role == chat::Role::Assistant);
    STD_INSIST(conversation->messages[1] != answer->message());

    const chat::MessageVersions oldVersions =
        harness.store.versionsOf(answer->message());

    STD_INSIST(oldVersions.count == 2);
    STD_INSIST(oldVersions.index == 0);
  }

  STD_TEST(EscapeCancelsInlinePromptEditing) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"original"));
    harness.sync();
    harness.arrange(900.0f, 500.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *view = static_cast<chatui::MessageView *>(list->child(0));

    harness.click(view->editButton());
    STD_INSIST(view->isEditing());
    harness.arrange(900.0f, 500.0f);
    view->editor()->focus();
    harness.key(cx::Key::Escape);
    STD_INSIST(!view->isEditing());
    STD_INSIST(harness.actions.edits == 0);
  }

  STD_TEST(VersionSwitcherFlipsEditedPromptsAndRestoresTheirBranches) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"first prompt"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"first answer"));
    harness.store.addMessage(0, chat::Role::User, StringView(u8"second prompt"));
    harness.store.addMessage(0, chat::Role::Assistant,
                             StringView(u8"second answer"));
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *first = static_cast<chatui::MessageView *>(list->child(0));

    harness.click(first->editButton());
    harness.arrange(900.0f, 600.0f);
    first->editor()->setValue(StringView(u8"edited prompt"));
    harness.click(first->saveEditButton());

    STD_INSIST(harness.actions.edits == 1);
    STD_INSIST(harness.store.activeConversation()->messages.length() == 1);

    // The fresh user message has the old prompt as its previous version.
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chat::Conversation *conversation = harness.store.activeConversation();
    chat::Message *edited = conversation->messages[0];

    STD_INSIST(StringView(edited->text) == StringView(u8"edited prompt"));

    auto *editedView = static_cast<chatui::MessageView *>(list->child(0));

    STD_INSIST(editedView->versionSwitcherVisible());
    STD_INSIST(editedView->versionCountText() == StringView(u8"2 / 2"));
    STD_INSIST(editedView->previousVersionButton() != nullptr);
    STD_INSIST(editedView->previousVersionButton()->windowBounds().w > 0.0f);
    STD_INSIST(!editedView->previousVersionButton()->Disabled());
    STD_INSIST(editedView->nextVersionButton()->Disabled());
    STD_INSIST(editedView->versionLabel() != nullptr);
    STD_INSIST(editedView->versionLabel()->windowBounds().w > 0.0f);

    harness.click(editedView->previousVersionButton());

    STD_INSIST(harness.actions.versionPicks == 1);
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    // The old branch comes back with its old prompt, answer and later turns.
    conversation = harness.store.activeConversation();
    STD_INSIST(conversation->messages.length() == 4);
    STD_INSIST(StringView(conversation->messages[0]->text) ==
               StringView(u8"first prompt"));
    STD_INSIST(StringView(conversation->messages[2]->text) ==
               StringView(u8"second prompt"));

    auto *oldView = static_cast<chatui::MessageView *>(list->child(0));

    STD_INSIST(oldView->versionSwitcherVisible());
    STD_INSIST(oldView->versionCountText() == StringView(u8"1 / 2"));
    STD_INSIST(oldView->previousVersionButton()->Disabled());
    STD_INSIST(!oldView->nextVersionButton()->Disabled());

    harness.click(oldView->nextVersionButton());

    STD_INSIST(harness.actions.versionPicks == 2);
    harness.sync();
    harness.arrange(900.0f, 600.0f);
    conversation = harness.store.activeConversation();
    STD_INSIST(conversation->messages.length() == 1);
    STD_INSIST(StringView(conversation->messages[0]->text) ==
               StringView(u8"edited prompt"));
  }

  STD_TEST(VersionSwitcherRestoresOldAnswerAndItsLaterTurns) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"question"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"old answer"));
    harness.store.addMessage(0, chat::Role::User, StringView(u8"follow up"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"later"));
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    auto *oldView = static_cast<chatui::MessageView *>(list->child(1));

    harness.click(oldView->regenerateButton());
    STD_INSIST(harness.actions.regenerates == 1);

    harness.sync();
    harness.arrange(900.0f, 600.0f);

    auto *newView = static_cast<chatui::MessageView *>(list->child(1));

    STD_INSIST(newView->versionSwitcherVisible());
    STD_INSIST(newView->versionCountText() == StringView(u8"2 / 2"));
    STD_INSIST(!newView->previousVersionButton()->Disabled());
    STD_INSIST(newView->nextVersionButton()->Disabled());

    harness.click(newView->previousVersionButton());

    STD_INSIST(harness.actions.versionPicks == 1);
    harness.sync();
    harness.arrange(900.0f, 600.0f);

    chat::Conversation *conversation = harness.store.activeConversation();

    STD_INSIST(conversation->messages.length() == 4);
    STD_INSIST(StringView(conversation->messages[1]->text) ==
               StringView(u8"old answer"));
    STD_INSIST(StringView(conversation->messages[3]->text) ==
               StringView(u8"later"));

    auto *restored = static_cast<chatui::MessageView *>(list->child(1));

    STD_INSIST(restored->versionSwitcherVisible());
    STD_INSIST(restored->versionCountText() == StringView(u8"1 / 2"));
    STD_INSIST(restored->previousVersionButton()->Disabled());
    STD_INSIST(!restored->nextVersionButton()->Disabled());
  }

  STD_TEST(TranscriptContextMenuCtrlCUsesCopyNotSelectAll) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"alpha beta"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    list->selectAllText();
    list->copySelection();
    const stl::Buffer expected(harness.root.clipboard().text());
    STD_INSIST(!expected.empty());

    auto *view = static_cast<chatui::MessageView *>(list->child(0));
    const cx::Rect box = view->textView()->windowBounds();
    const cx::Point point{box.x + 8.0f, box.y + 5.0f};

    cx::Event event;
    event.type = cx::EventType::MouseDown;
    event.button = cx::MouseButton::Right;
    event.pos = point;
    STD_INSIST(harness.root.handle(event));
    event.type = cx::EventType::MouseUp;
    harness.root.handle(event);

    chatui::ContextMenu *menu = harness.ui->contextMenu();
    STD_INSIST(menu != nullptr && menu->isOpen());

    harness.root.clipboard().set(cx::StringView());
    harness.key(cx::Key::C, cx::Mods::Ctrl);

    STD_INSIST(!menu->isOpen());
    STD_INSIST(harness.root.clipboard().text() == StringView(expected));
  }

  STD_TEST(TranscriptContextMenuTabStaysInTheMenu) {
    Harness harness;

    harness.store.addMessage(0, chat::Role::User, StringView(u8"hello there"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    auto *view = static_cast<chatui::MessageView *>(
        harness.ui->main()->messages()->child(0));
    const cx::Rect box = view->textView()->windowBounds();
    const cx::Point point{box.x + 8.0f, box.y + 5.0f};

    cx::Event event;
    event.type = cx::EventType::MouseDown;
    event.button = cx::MouseButton::Right;
    event.pos = point;
    STD_INSIST(harness.root.handle(event));
    event.type = cx::EventType::MouseUp;
    harness.root.handle(event);

    chatui::ContextMenu *menu = harness.ui->contextMenu();
    STD_INSIST(menu != nullptr && menu->isOpen());

    cx::View *focused = harness.root.focused();
    harness.key(cx::Key::Tab);
    STD_INSIST(menu->isOpen());
    STD_INSIST(harness.root.focused() == focused);
  }

  STD_TEST(SelectionSurvivesSettingsRevision) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.store.addMessage(0, chat::Role::User, StringView(u8"alpha"));
    harness.store.addMessage(0, chat::Role::Assistant, StringView(u8"beta"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    chatui::MessageList *list = harness.ui->main()->messages();
    list->selectAllText();
    list->copySelection();
    const stl::Buffer expected(harness.root.clipboard().text());
    STD_INSIST(!expected.empty());

    harness.root.clipboard().set(cx::StringView());
    harness.store.setModel(StringView(u8"other-model"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    STD_INSIST(list->hasSelection());
    list->copySelection();
    STD_INSIST(harness.root.clipboard().text() == StringView(expected));
  }

  STD_TEST(SettingsFieldsReloadWhenTheChatChanges) {
    Harness harness;

    harness.store.renameChat(0, StringView(u8"Before"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);

    harness.actions.settingsOpen = true;
    harness.ui->main()->sync(harness.store, true);
    harness.arrange(900.0f, 400.0f);

    chatui::SettingsPane *settings = harness.ui->main()->settings();
    STD_INSIST(StringView(settings->titleField()->Value()) ==
               StringView(u8"Before"));

    // An external/auto rename while the pane is visible must refresh the field.
    harness.store.renameChat(0, StringView(u8"Auto title"));
    harness.sync();
    harness.arrange(900.0f, 400.0f);
    STD_INSIST(StringView(settings->titleField()->Value()) ==
               StringView(u8"Auto title"));

    // Selecting another chat refreshes the fields too.
    harness.store.createChat();
    harness.sync();
    harness.arrange(900.0f, 400.0f);
    STD_INSIST(StringView(settings->titleField()->Value()) ==
               StringView(u8"New chat"));
  }

  STD_TEST(ComposerMouseSelectionAndOutsideReleaseWork) {
    Harness harness;
    harness.root.clipboard().install(nullptr, nullptr, nullptr);
    harness.root.clipboard().set(cx::StringView());

    harness.sync();
    harness.arrange(900.0f, 400.0f);

    cx::TextArea *input = harness.ui->main()->input();
    input->setValue(StringView(u8"hello world"));
    harness.ui->main()->focusInput();
    harness.arrange(900.0f, 400.0f);

    const cx::Rect inputBox = input->windowBounds();
    const cx::Rect transcriptBox =
        harness.ui->main()->messages()->windowBounds();
    const cx::Rect viewBox{inputBox.x + harness.root.theme().insetX,
                           inputBox.y + harness.root.theme().insetY, 0.0f, 0.0f};
    const cx::Point y0{0.0f, viewBox.y + 5.0f};

    const auto mouse = [&](cx::EventType type, cx::MouseButton button,
                           cx::Point point) {
      cx::Event event;
      event.type = type;
      event.button = button;
      event.pos = point;
      return harness.root.handle(event);
    };

    // A drag inside the field selects "hello".
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     cx::Point{viewBox.x + 2.0f, y0.y}));
    STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                     cx::Point{viewBox.x + 5.0f * 8.0f + 2.0f, y0.y}));
    STD_INSIST(mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
                     cx::Point{viewBox.x + 5.0f * 8.0f + 2.0f, y0.y}));

    STD_INSIST(input->selection() == StringView(u8"hello"));

    harness.key(cx::Key::C, cx::Mods::Ctrl);
    STD_INSIST(harness.root.clipboard().text() == StringView(u8"hello"));

    // Dragging out of the field into the transcript keeps extending and
    // releasing there ends the drag through ChatRoot's forwarding.
    STD_INSIST(mouse(cx::EventType::MouseDown, cx::MouseButton::Left,
                     cx::Point{viewBox.x + 2.0f, y0.y}));
    STD_INSIST(input->selectionDragging());
    STD_INSIST(mouse(cx::EventType::MouseMove, cx::MouseButton::Left,
                     cx::Point{transcriptBox.x + transcriptBox.w * 0.5f,
                               transcriptBox.y + transcriptBox.h * 0.5f}));
    STD_INSIST(mouse(cx::EventType::MouseUp, cx::MouseButton::Left,
                     cx::Point{transcriptBox.x + transcriptBox.w * 0.5f,
                               transcriptBox.y + transcriptBox.h * 0.5f}));

    STD_INSIST(!input->selectionDragging());
    STD_INSIST(input->selection() == StringView(u8"hello world"));
  }
}
