#include <app/chat/app.h>
#include <app/chat/ui.h>

// build.py compiles only *_ut.cpp files into the test binary.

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
  stl::Buffer lastModel{};
  stl::Buffer lastPrompt{};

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
  void selectModel(stl::StringView model) override {
    doc.setModel(model);
    lastModel = stl::Buffer(model);
    ++modelPicks;
  }

  void toggleSettings() override { settingsOpen = !settingsOpen; }
  void clearChat() override {}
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

  bool settingsOpen = false;
};

struct Harness {
  cx::ViewRoot root;
  chat::ChatStore store;
  FakeActions actions;
  chatui::ChatRoot *ui = nullptr;

  Harness() : actions(root, store) {
    cx::setBricksTextBackend(nullptr);

    ui = root.make<chatui::ChatRoot>();
    ui->build(root, &actions);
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

  // A status change must damage the header strip only: the window loop keys the
  // damage-preserving present off this, and a whole-window damage would make
  // every token of a stream repaint the full frame.
  STD_TEST(StatusChangeDamagesOnlyTheHeader) {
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

    STD_INSIST(bounds.y < 60.0f);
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
    STD_INSIST(!hasText(damaged, StringView(u8"System prompt")));

    // What the loop does before presenting: force a complete frame.
    harness.root.invalidate();
    harness.arrange(1180.0f, 800.0f);

    cx::DrawList full;

    STD_INSIST(harness.root.paint(full));
    STD_INSIST(hasText(full, StringView(u8"System prompt")));
    STD_INSIST(full.size() > damaged.size());
  }

  // A header value wider than its box used to paint over the next label (the
  // status ended up under the model name at the first, smaller window size).
  STD_TEST(HeaderTextFitsItsBox) {
    Harness harness;

    harness.store.setModel(StringView(u8"deepseek-v4.1-flash"));
    harness.ui->main()->setStatus(
        StringView(u8"Waiting for the first token..."), false);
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
    STD_INSIST(model->text != StringView(u8"deepseek-v4.1-flash"));
    STD_INSIST(model->text.endsWith(StringView(u8"\xE2\x80\xA6")));

    // No room for the status at 760 px: it must not be painted at all rather
    // than run under the buttons.
    STD_INSIST(findText(narrow, StringView(u8"Waiting")) == nullptr);

    // Widening the window restores both full values.
    harness.arrange(1180.0f, 800.0f);

    cx::DrawList wide;

    STD_INSIST(harness.root.paint(wide));

    const cx::DrawCommand *fullModel = findText(wide, StringView(u8"deepseek"));

    STD_INSIST(fullModel != nullptr);
    STD_INSIST(fullModel->text == StringView(u8"deepseek-v4.1-flash"));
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

    harness.click(harness.ui->sidebar()->child(0));

    STD_INSIST(harness.actions.newChats == 1);
  }

  STD_TEST(ChatRowSelectsTheConversation) {
    Harness harness;

    harness.store.createChat();
    harness.store.addMessage(0, chat::Role::User, StringView(u8"first"));
    harness.store.addMessage(1, chat::Role::User, StringView(u8"second"));
    harness.store.selectChat(1);
    harness.sync();
    harness.arrange();

    auto *row = static_cast<chatui::ChatRow *>(harness.ui->sidebar()->child(1));

    STD_INSIST(row->titleButton() != nullptr);
    STD_INSIST(harness.store.active() == 1);

    harness.click(row->titleButton());

    STD_INSIST(harness.store.active() == 0);
  }

  STD_TEST(DeleteButtonDeletesTheConversation) {
    Harness harness;

    harness.store.createChat();
    harness.sync();
    harness.arrange();

    auto *row = static_cast<chatui::ChatRow *>(harness.ui->sidebar()->child(2));

    harness.click(row->deleteButton());

    STD_INSIST(harness.actions.deletes == 1);
    STD_INSIST(harness.store.count() == 1);
  }

  STD_TEST(ModelListButtonsPickTheModel) {
    Harness harness;
    const stl::StringView models[] = {StringView(u8"alpha"),
                                      StringView(u8"beta")};

    harness.ui->sidebar()->setModels(models, 2);
    harness.sync();
    harness.arrange();

    // 0 new chat; 1..count chat rows; then the "Chat" caption, the settings
    // and clear buttons, the "Models" caption, then the model buttons.
    const size_t firstModel = 1 + harness.store.count() + 4;

    STD_INSIST(harness.ui->sidebar()->childCount() > firstModel);
    harness.click(harness.ui->sidebar()->child(firstModel + 1));

    STD_INSIST(harness.actions.modelPicks == 1);
    STD_INSIST(StringView(harness.store.model()) == StringView(u8"beta"));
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
}
