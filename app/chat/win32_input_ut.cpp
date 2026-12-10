// Typed text on the Win32 host: the layout character rides on the KeyDown
// event (ToUnicode), a WM_CHAR for the same keystroke is a duplicate, and a
// surrogate pair (an emoji) becomes one four-byte UTF-8 commit.
#ifdef _WIN32

    #include <mol/host/win32.h>

    #include <std/str/view.h>
    #include <std/tst/ut.h>

    #include <windows.h>

using namespace stl;

namespace {
// Drains whatever the host queued and returns the next event, or false.
bool nextEvent(cx::Win32Host &host, cx::Event &event) { return host.poll(event); }

// The first code point of a UTF-8 run as the UTF-16 unit WM_CHAR carries.
u32 firstUnit(stl::StringView text) {
  const u8 *at = text.data();

  if (text.length() == 1) {
    return at[0];
  }
  if (text.length() == 2) {
    return ((u32)(at[0] & 0x1Fu) << 6) | (u32)(at[1] & 0x3Fu);
  }
  if (text.length() == 3) {
    return ((u32)(at[0] & 0x0Fu) << 12) | ((u32)(at[1] & 0x3Fu) << 6) |
           (u32)(at[2] & 0x3Fu);
  }

  return 0;
}

bool textIs(cx::Event const &event, stl::StringView expected) {
  return event.type == cx::EventType::CompositionCommit &&
         event.text == expected;
}

// Drains the queue and reports whether any committed text arrived.
bool drainsToText(cx::Win32Host &host) {
  cx::Event event;
  bool committed = false;

  while (host.poll(event)) {
    committed = committed || event.type == cx::EventType::CompositionCommit;
  }

  return committed;
}
} // namespace

STD_TEST_SUITE(ChatWin32Input) {
  STD_TEST(TypesCyrillicThroughWmChar) {
    cx::Win32Host host(
        cx::HostConfig{u8"chat-input-test", cx::Size{64.0f, 48.0f}, 1.0f});

    STD_INSIST(host.available());

    HWND window = static_cast<HWND>(host.windowHandle());

    STD_INSIST(window != nullptr);

    SendMessageW(window, WM_CHAR, 0x041Fu /* П */, 0);

    cx::Event event;

    STD_INSIST(nextEvent(host, event));
    STD_INSIST(textIs(event, StringView(u8"П")));
  }

  // An emoji is one code point above the BMP: Windows sends the UTF-16 pair as
  // two WM_CHAR messages, and the host must commit it once, as UTF-8.
  STD_TEST(CombinesSurrogatePairIntoOneEmoji) {
    cx::Win32Host host(
        cx::HostConfig{u8"chat-input-test", cx::Size{64.0f, 48.0f}, 1.0f});

    HWND window = static_cast<HWND>(host.windowHandle());

    STD_INSIST(window != nullptr);

    SendMessageW(window, WM_CHAR, 0xD83Du /* high */, 0);
    SendMessageW(window, WM_CHAR, 0xDE00u /* low: U+1F600 */, 0);

    cx::Event event;

    STD_INSIST(nextEvent(host, event));
    STD_INSIST(textIs(event, StringView(u8"\xF0\x9F\x98\x80")));
    STD_INSIST(!drainsToText(host));
  }

  // A printable key types its character with the KeyDown event; the WM_CHAR
  // Windows generates for the same keystroke must not type it twice.
  STD_TEST(DropsTheDuplicateWmChar) {
    cx::Win32Host host(
        cx::HostConfig{u8"chat-input-test", cx::Size{64.0f, 48.0f}, 1.0f});

    HWND window = static_cast<HWND>(host.windowHandle());

    STD_INSIST(window != nullptr);

    SendMessageW(window, WM_KEYDOWN, 'A', 0x001E0001);

    cx::Event event;

    STD_INSIST(nextEvent(host, event));
    STD_INSIST(event.type == cx::EventType::KeyDown);
    STD_INSIST(!event.text.empty());

    // Whatever the layout attached to the key (this machine types Russian from
    // the same physical key), the WM_CHAR for that keystroke is the duplicate.
    const u32 unit = firstUnit(event.text);

    STD_INSIST(unit != 0);

    SendMessageW(window, WM_CHAR, unit, 0);

    STD_INSIST(!drainsToText(host));
  }

  // A character with no key of its own (an emoji picker, a symbol inserted by a
  // tool) still commits through WM_CHAR.
  STD_TEST(CommitsATextOnlyCharacter) {
    cx::Win32Host host(
        cx::HostConfig{u8"chat-input-test", cx::Size{64.0f, 48.0f}, 1.0f});

    HWND window = static_cast<HWND>(host.windowHandle());

    STD_INSIST(window != nullptr);

    SendMessageW(window, WM_UNICHAR, 0x1F389u /* 🎉 */, 0);

    cx::Event event;

    STD_INSIST(nextEvent(host, event));
    STD_INSIST(textIs(event, StringView(u8"\xF0\x9F\x8E\x89")));
  }
}

#endif
