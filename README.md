# mini-llm-chat

A desktop chat client for an OpenAI-compatible LLM, written in C++26 on top of
[cxmol](https://github.com/Nikita-prog-art/cxmol) (widgets, text, hosts) and
[stdwin](https://github.com/Nikita-prog-art/stdwin) (the standard library).
It talks to a local [safeproxy](~/projects/safeproxy) at
`http://127.0.0.1:8787/v1` and builds natively on Linux and cross-compiles to a
Windows `.exe` from the same sources. The window follows the
[DeepSeek chat demo](https://github.com/deepseek-ai/chat-demo): a near-black
sidebar with the conversation list and models, a quiet header, right-aligned
user bubbles, a muted "Thought" block, and a rounded composer with a model chip
and a round send button.

![The chat window: sidebar with conversations, models and settings next to the transcript](docs/screenshot-chat.png)

![The settings pane: chat title and system prompt](docs/screenshot-settings.png)

## What it does

* **Streaming answers over SSE**, including the `reasoning_content` deltas of a
  reasoning model (rendered muted above the answer behind a collapsible
  `Thought` header: click it or focus it and press Space/Enter to hide/show the
  block).
* **Markdown and TeX for the answer**: when generation finishes, the model's text
  (never the thought block) is re-rendered as Markdown — headings, **bold**,
  *italic*, inline code, fenced code cards, bullet/ordered lists, blockquotes
  and styled links — with TeX math inside `$...$` / `$$...$$` (and `\(...\)` /
  `\[...\]`): fractions, roots, scripts, Greek letters, operators, sums and
  integrals with limits, matrices, aligned rows and `\boxed` frames. A formula outside the
  supported subset stays visible as its source text. While tokens stream, the
  answer stays plain text.
* **Text selection and copy**: drag with the left button across the transcript
  (including rendered Markdown and TeX) to select, double-click a word to select
  it (a TeX formula is selected whole), triple-click a paragraph to select it, `Ctrl+A`
  to select the whole visible transcript, `Ctrl+C` to copy and `Esc` to clear.
  Right-clicking the transcript opens a menu with Copy, Select all and Clear
  selection; right-clicking the composer opens Cut, Copy, Paste and Select all.
  Copy takes the visible text; a selected TeX formula copies its raw `$...$` /
  `$$...$$` source.
* **Message actions and versions** under each bubble: copy any prompt or answer,
  edit an old prompt inline (Enter/Cancel to apply or discard, Shift+Enter for a
  newline), and regenerate an assistant answer from its question. Editing or
  regenerating archives the old branch and starts a new sibling version; a
  `1 / 2` switcher under messages with siblings flips between versions and
  restores each branch's later turns.
* **Several conversations** in the sidebar, sorted newest-first by the last
  message activity (a new message or a freshly created chat moves to the top):
  new, select, delete (the row's `...` button opens a menu with Delete chat),
  auto-title from the first user message, rename in the settings pane.
* **Model and reasoning pickers** in the composer, filled from `GET /v1/models`
  (models and their `reasoning_options`); the selected model and effort are
  persisted and sent with each request.
* **System prompt** (sent with every request) and the chat title, edited in the
  settings pane (see `docs/screenshot-settings.png`).
* **Stop** while a response streams: the send button turns into `Stop` and the
  partial answer stays in the transcript.
* **Persistence**: the whole document (chats, messages, reasoning, active chat,
  selected model, system prompt) is saved as JSON and restored on the next run.
  Saves write a synced temporary file and replace the target atomically; a save
  failure is shown in the status line. A corrupt saved file is preserved as
  `<state>.bak` before anything new is written (if the backup itself fails,
  saving stays disabled to protect the original).
* **Density-aware rendering**: the view tree arranges in logical pixels and the
  frame is rasterized at the window's physical size (`ScaledTextBackend`), so a
  150-160% Windows display gets crisp glyphs instead of a stretched bitmap
  (`docs/hidpi-compare.png`: nearest-neighbour upscale on top, density-2 render
  below).
* **Damage-preserving present**: the RGBA canvas survives between frames; a
  frame repaints only the rectangles the tree reports as damaged — they are
  cleared, rasterized with `rasterize(list, canvas, backend, damage)` and handed
  to `Host::present(canvas, damage)`, so an unchanged pixel is neither blended
  nor copied (the Win32 host copies just those rows into its retained DIB and
  BitBlts them). A resize or a density change repaints the whole frame.
* **Headless rendering** (`--headless --shot=…`, `--density=N`) for
  deterministic screenshots and protocol gates, on Linux and on Windows.
* **No per-request threads**: the window, frame loop and app fiber run on one
  executor worker; requests are stackful fibers parked on stdwin's IO reactor,
  ticked from the frame loop while it waits, with no locks or callback racing
  with paint.

## Requirements

* A C++26 compiler; the project is developed with `clang-22` / `llvm-ar-22`.
* Python 3 (the build driver is cxmol's `dev/runner.py`).
* The two submodules (`third_party/cxmol` includes `third_party/stdwin`).
* Native Linux: `SDL3`, `SDL3_ttf`, `freetype2`, `pango`/`pangoft2`, EGL/GLESv2
  (all optional at link time, but SDL3 gives the window and SDL_ttf the real
  glyphs) and `xxhash` (`libxxhash-dev`; there is no pkg-config file, the build
  adds `-lxxhash` itself).
* A running safeproxy:
  `cd ~/projects/safeproxy && ./bin/safeproxy --config config.example.yaml`.

## Build and run (Linux)

```sh
git submodule update --init --recursive

# stdwin's static library for this toolchain (once):
(cd third_party/cxmol/third_party/stdwin &&
 CC=clang-22 CXX=clang++-22 AR=llvm-ar-22 ./build -B .build -j "$(nproc)" libstd)

./build -j "$(nproc)"     # builds libmol.a, libchat.a, .build/app/chat, .build/tst/test
./.build/app/chat         # the window
```

`./build` is a thin wrapper that exports `CC`/`CXX`/`AR` and runs cxmol's
`dev/runner.py` with this project's `build.py` (the same DSL cxmol and stdwin
use: `library`, `program`, `command`, `pkg_config`, `build.glob`, `$(S)`/`$(B)`).

### Command line

```
chat [--headless] [--demo] [--shot=FILE.bmp] [--window-shot=FILE.bmp]
     [--window-shot-delay=N] [--state=FILE.json]
     [--url=http://127.0.0.1:8787/v1] [--send=TEXT] [--stop-ms=N]
     [--settings] [--size=WxH]
```

* `--state` (or `CHAT_STATE_PATH`) overrides the document path. The default is
  `$XDG_DATA_HOME/mini-llm-chat/state.json`
  (`$HOME/.local/share/mini-llm-chat/state.json`), or
  `%APPDATA%\mini-llm-chat\state.json` on Windows.
* `--demo` fills a throwaway conversation (Russian samples) for a screenshot;
  without an explicit `--state` it never reads or writes the real saved state.
* `--headless` without `--state` also runs in memory only, so protocol gates and
  screenshots cannot alter the user's document.
* `--headless --shot=x.bmp` paints one frame into an offscreen canvas and writes
  a 24-bit BMP; `--send` performs one real request first, `--stop-ms=N` cancels
  it after N ms, `--settings` opens the settings pane, `--density=N` renders the
  shot at N× logical pixels, also fractional (`--density=1.25`), which is the
  physical-size path used on HiDPI windows.

### Keyboard

`Enter` sends, `Shift+Enter` inserts a newline, `Ctrl+A/C/X/V` select all,
copy, cut and paste, arrows/`Home`/`End` move the caret (Up/Down keep the column
across wrapped lines), `Esc` leaves the input. In the composer, dragging selects
text, double-click selects a word, triple-click selects a paragraph (dragging
continues the selection), and the wheel scrolls the field when it overflows. In the transcript, drag with the
left button to select across messages (raw thoughts, plain text, rendered
Markdown and TeX), double-click a word or triple-click a paragraph to select it (dragging
continues the selection),
`Ctrl+A` selects the visible transcript, `Ctrl+C` copies and `Esc` clears the
selection. Right-click opens a context menu: the transcript offers Copy, Select
all and Clear selection, the composer offers Cut, Copy, Paste and Select all. The wheel scrolls the transcript and the sidebar;
the transcript sticks to the bottom while a response streams unless you scroll
up.

## Windows cross build

The Windows target uses the Win32 host (UIA included) and the DirectWrite text
backend; there is no SDL and no pkg-config, and `build.py` links the Win32
libraries itself. It is cross-compiled with the nix mingw-clang
toolchain:

```sh
nix_clang='pkgsCross.mingw-ucrt-x86_64-llvm.buildPackages.llvmPackages_23.clang'

# stdwin for Windows (once):
(cd third_party/cxmol/third_party/stdwin &&
 nix-shell -p "$nix_clang" --run '
   CC=x86_64-w64-mingw32-clang CXX=x86_64-w64-mingw32-clang++ \
   AR=x86_64-w64-mingw32-ar ./build --target x86_64-w64-mingw32 \
   -B .build-win -j 20 libstd')

nix-shell -p "$nix_clang" --run '
  CC=x86_64-w64-mingw32-clang CXX=x86_64-w64-mingw32-clang++ \
  AR=x86_64-w64-mingw32-ar ./build --target x86_64-w64-mingw32 -B .build-win \
  -j 20 chat test'

./.build-win/app/chat.exe --headless --demo --shot=.tmp/win.bmp
```

Fonts come from the system, never from the checkout: the app is a chain of
regular, symbol, emoji, bold/italic, monospace and math faces (see
[Typography](#typography)). On Windows that is Segoe UI, Segoe UI Symbol, Segoe
UI Emoji, the Segoe UI bold/italic variants, Consolas and Cambria Math from
`%WINDIR%\Fonts`; the `CX_DWRITE_*_FONT` variables below override them, e.g. to
test another face.

## Typography

No font file ships with the app (the DejaVu copy under `mol/text/sdl_ttf` is the
cxmol library's own test font, not part of `chat`). The app builds a
`cx::FontChain` from the system faces:

| Face | Windows | Linux |
| --- | --- | --- |
| UI | `%WINDIR%\Fonts\segoeui.ttf` (Segoe UI) | fontconfig `sans` |
| Symbol | `seguisym.ttf` (Segoe UI Symbol) | fontconfig charset match (`2191 2699 25a0`) |
| Emoji | `seguiemj.ttf` (COLR/CPAL) | fontconfig `emoji` (Noto Color Emoji) |
| Bold | `segoeuib.ttf` | fontconfig `sans:bold` |
| Italic | `segoeuii.ttf` | fontconfig `sans:italic` |
| Bold italic | `segoeuiz.ttf` | fontconfig `sans:bold:italic` |
| Monospace | `consola.ttf` (Consolas) | fontconfig `monospace` |
| Math | `cambria.ttc` (Cambria Math) | fontconfig `math` |

The chain picks a face per cluster from the style's family/weight/slant
preference first, then by coverage (`covers()`), and rasterizes each face group
separately, so a Cyrillic + emoji line costs nothing extra until the line
actually mixes faces; a run one face covers is a pass-through. A missing face
(machine without a math font, a style variant that matches an already chosen
file) is dropped from the chain and the text falls back to the earlier faces. Runs with
color glyphs take the premultiplied RGBA path (`rasterizeColor()`): palette
layers on Windows, FreeType BGRA bitmaps on Linux, both alpha-blended over the
canvas. A system without an emoji font is not an error, emoji then come out as
the UI face's `.notdef`, and the chain drops the duplicate match instead of
shaping the same face twice.

Emoji *sequences* are shaped, not just glyphs: cluster boundaries follow UAX#29
GB11/GB12-13 (a ZWJ keeps the next base, regional indicators pair up), a cluster
with emoji presentation goes to the color face, and the platform shaper composes
it — DirectWrite on Windows, HarfBuzz on Linux for that cluster only (plain text
keeps the FreeType per-code-point metrics). Flags (`🇷🇺`), keycaps (`1️⃣`) and
skin tones (`👍🏽`) come out as one glyph on Linux; on Windows Segoe UI Emoji
simply has no flag images, so a flag shows as its two letters. A sequence the
font does not carry falls back to the pieces (Noto Color Emoji has a placeholder
for the ZWJ family).

Overrides (first one wins over the platform lookup):

| Variable | Linux | Windows |
| --- | --- | --- |
| UI face | `CX_FONT_PATH` | `CX_DWRITE_FONT` |
| Symbol face | `CX_SYMBOL_FONT_PATH` | `CX_SYMBOL_FONT` |
| Emoji face | `CX_EMOJI_FONT_PATH` | `CX_DWRITE_EMOJI_FONT` |
| Bold face | `CX_BOLD_FONT_PATH` | `CX_DWRITE_BOLD_FONT` |
| Italic face | `CX_ITALIC_FONT_PATH` | `CX_DWRITE_ITALIC_FONT` |
| Bold italic face | `CX_BOLD_ITALIC_FONT_PATH` | `CX_DWRITE_BOLD_ITALIC_FONT` |
| Monospace face | `CX_MONO_FONT_PATH` | `CX_DWRITE_MONO_FONT` |
| Math face | `CX_MATH_FONT_PATH` | `CX_DWRITE_MATH_FONT` |

## Tests

```sh
./.build/tst/test                            # our layer: JSON, SSE, HTTP, store, UI
CHAT_LLM_TEST=1 ./.build/tst/test -f LlmHttp # live safeproxy checks
./.build/tst/test -f ChatUi                  # the view tree against a fake controller
./.build/tst/test -f ChatStore               # persistence round-trip

# the toolkit's own suite, from the submodule:
(cd third_party/cxmol && ./build -j 20 test && ./.build/tst/test)
```

`./chat` and `./test` in the repository root are convenience links the build
publishes; they follow the last target built, so a Windows cross build repoints
them at the `.exe`. Scripts should use `.build/app/chat` / `.build/tst/test`.

The headless gate is also a test: `./.build/app/chat --headless --demo --shot=…` exits 0
and prints `chat headless ok nodes=… commands=… messages=… model=…`. A headless
`--send` whose chat request fails, or a run that hits the 120 s request deadline,
exits 1 (and that failure is printed on stderr).

## Code map

| Path | Role |
| --- | --- |
| `app/chat/main.cpp` | host selection, frame loop (`poll → pump → sync → arrange → paint`), headless harness, BMP writer |
| `app/chat/present.{h,cpp}` | CPU present: `ScaledTextBackend` (density), display-list scaling, `Presenter` (persistent canvas, full and damage-limited frames) |
| `app/chat/app.{h,cpp}` | `ChatApp`: owns the store and both clients, implements the views' command interface, turns sink callbacks into store mutations |
| `app/chat/actions.h` | lightweight `AppActions` command interface the views call; no brick/store includes |
| `app/chat/ui.{h,cpp}` | hand-written view tree: `ChatRoot`, `Sidebar`, `ChatRow`, `MainPane`, `MessageList`, `MessageView`, `SettingsPane` |
| `app/chat/store.{h,cpp}` | `ChatStore`: root settings + per-chat slots, each chat has its own pool for the title and a message pool for messages/text (cleared/deleted independently), JSON load/save, revision counter |
| `app/chat/json.{h,cpp}` | allocation-bounded JSON DOM for the wire format |
| `app/chat/sse.{h,cpp}` | incremental Server-Sent-Events decoder |
| `app/chat/llm_http.{h,cpp}` | `HttpRequest`: one fiber per HTTP/1.1 request on the IO reactor (plain `http://`, chunked + content-length) |
| `app/chat/llm_client.{h,cpp}` | `ChatClient` (streamed deltas → `ChatSink`) and `ModelsClient` |
| `app/chat/*_ut.cpp` | the tests, next to the code they exercise |

The tree is deliberately hand-written instead of generated from a
`.view.tree`: the sidebar and the transcript are dynamic (one row per chat, one
bubble per message). A structural revision sync reconciles and reuses those
rows and bubbles instead of rebuilding the tree, and the transcript is a custom
`Scroll` subclass that stacks variable-height wrapped bubbles and uses
`Scroll`'s sticky-bottom mode to follow streaming answers until the reader
scrolls up.

Presentation state lives in the arena: `main` gives each `ViewRoot` a
`BricksContext` in the app pool (`setBricksTheme`, `setTextBackend`,
`setClipboard`) and the host installs system clipboard hooks on the app's
`Clipboard`. Bricks resolve theme, text backend and clipboard through their
attached view; the process-wide `bricksTheme()`/`bricksTextBackend()`/
`clipboard()` remain only as compatibility defaults for standalone views and
tests.

### Toolkit additions (upstreamed to cxmol)

`block`, `Paragraph` and `TextArea` did not exist in cxmol, and the chat input
and message body need them:

* [`mol/text/chain.h`](third_party/cxmol/mol/text/chain.h) — the font chain: one
  face per cluster, color runs (the app's system fonts)
* [`mol/text/block.h`](third_party/cxmol/mol/text/block.h) — multi-line/wrapped
  line layout on top of `TextBackend::breakLines`: one paragraph per `\n`
  (a trailing newline yields a final empty line), greedy wrapping, line metrics,
  `blockLineAt` / `blockOffsetAtX` for caret math.
* [`mol/bricks/paragraph.h`](third_party/cxmol/mol/bricks/paragraph.h) — a
  wrapped, variable-height read-only text brick with `Text`, `Muted`, `Align`
  and a layout memoized by width and text length; selection offsets, hit-testing,
  word ranges and highlight painting.
* [`mol/text/selection.h`](third_party/cxmol/mol/text/selection.h) — shared
  selectable-run geometry for read-only widgets: flat-text offsets, hit-testing,
  word ranges, copying and highlight painting, with atomic runs for formulas.
* [`mol/bricks/text_area.h`](third_party/cxmol/mol/bricks/text_area.h) — the
  multi-line editor: 4 KiB fixed buffer, caret/selection, clipboard, visual
  Up/Down/Home/End, click-to-caret, internal scroll, `Rows`/`MaxHeight`, IME
  composition commit, `Enter` → `Submit`.
* [`mol/text/tex.h`](third_party/cxmol/mol/text/tex.h) — the TeX math typesetter:
  `cx::tex::layout(formula, baseSize, display)` returns positioned text/rule
  primitives (or `ok=false` so the caller keeps the source): fractions, roots,
  scripts, Greek letters, operators, sums/integrals with limits, matrices,
  aligned rows and `\boxed` frames.
* [`mol/bricks/markdown.h`](third_party/cxmol/mol/bricks/markdown.h) — the
  `MarkdownView` brick plus its parser/layout: headings, bold/italic, inline
  and fenced code, lists, quotes, rules, styled links, inline `$...$` and
  display `$$...$$` TeX; colors come from the installed `Theme` (`link`,
  `divider`, `surface`, `text`, `muted`). `MarkdownView` exposes the same
  selection API as `Paragraph`: rendered text copies visibly and formula runs
  copy their raw source.
* [`mol/bricks/scroll.h`](third_party/cxmol/mol/bricks/scroll.h) — `Scroll`
  gained an opt-in sticky-bottom mode (`setStickToBottom` / `scrollToBottom`):
  it follows growing content until the reader scrolls away and re-arms near the
  bottom. A subclass overrides `arrangeChildren` to keep the pin around a
  custom column layout.

They live in cxmol master and are built by this project from the submodule;
`third_party/cxmol` is pinned at the newer commit.

## Design notes and current limits

* **Fibers, not per-request threads.** `HttpRequest` runs as a stackful fiber on
  stdwin's IO reactor; connect/send/recv read as straight-line calls and park
  only the fiber while the frame loop keeps painting. The window thread owns one
  executor worker and a `MainExecutor` ticked by the host wait hook, so sink
  callbacks run on the same thread as paint and need no locks. `ChatClient`
  keeps one chat request in flight; cancelling silences the old fiber and the
  next request gets isolated state.
* **Store revisions.** Structural changes (chat list, message count, title,
  model, prompt) bump `ChatStore::revision()`; the controller reconciles the
  sidebar and transcript then, reusing existing rows and message views and
  retaining detached ones in small spare lists. Streaming text appends do not
  bump it: the live assistant bubble copies the growing buffer each frame
  instead, so neither the scroll position nor the tree is rebuilt 60 times per
  second.
* **Plain HTTP only** (`http://` check in `HttpRequest::start`): the expected peer
  is a loopback proxy. There is no TLS.
* **Caret columns are LTR prefix widths.** Lines are laid out by the backend
  (bidi included), but the editor's hit test and Up/Down target use the width of
  the logical prefix, which is exact for the LTR case and an approximation for
  mixed-direction paragraphs.
* **Links are not clickable yet**: Markdown links are styled and underlined but
  clicking one does not open a browser. Text selection copies visible text; TeX
  formulas are atomic and copy their raw source. While a response streams, its
  text (and the thought block) stays raw; Markdown+TeX is rendered once
  generation finishes. Editing or regenerating adds a sibling version and
  preserves the old branch; the switcher under the message selects a version.
* Switching chats or clearing while a response streams stops that response.

## Acknowledgements

[`cxmol`](https://github.com/Nikita-prog-art/cxmol) (M1 brick set, hosts, frame
model, molc) and [`stdwin`](https://github.com/Nikita-prog-art/stdwin) (`stl::`
containers, sockets, threads, files) are separate projects by the same author;
this repository vendors them as submodules and builds them from source.
