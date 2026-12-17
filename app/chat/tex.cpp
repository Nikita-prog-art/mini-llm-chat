#include <app/chat/tex.h>

#include <mol/bricks/theme.h> // bricksTextBackend()

#include <std/str/view.h>

namespace chattex {
using cx::f32;

namespace {
constexpr u32 none = 0xFFFFFFFFu;

// Symbol classification flags.
constexpr u8 fItalic = 1;
constexpr u8 fBold = 2;
constexpr u8 fMath = 4;
constexpr u8 fMono = 8;
// A binary operator or a relation gets medium spacing from its neighbours.
constexpr u8 fBinary = 0x10;
constexpr u8 fRelation = 0x20;

// Matrix flags (low three bits are the delimiter).
constexpr u8 mAligned = 0x10;
constexpr u8 mLeft = 0x20;

enum class NodeKind : u8 {
  Row,
  Symbol,
  Space,
  Frac,
  Sqrt,
  Script,
  Limits,
  Op,
  Matrix,
  Delimited,
  Text,
};

struct Node {
  NodeKind kind = NodeKind::Row;
  u32 a = none;
  u32 b = none;
  u32 c = none;
  u32 first = 0;
  u32 count = 0;
  u32 cols = 0;
  stl::StringView text{};
  stl::StringView text2{};
  f32 extra = 0.0f;
  u8 flags = 0;
};

struct Metrics {
  f32 w = 0.0f;
  f32 asc = 0.0f;
  f32 desc = 0.0f;
};

cx::TextStyle styleOf(u8 flags, f32 size) {
  cx::TextStyle style{};

  style.size = size;
  style.weight = (flags & fBold) != 0 ? 700.0f : 400.0f;
  style.italic = (flags & fItalic) != 0;

  if ((flags & fMath) != 0) {
    style.family = cx::FontFamily::Math;
  } else if ((flags & fMono) != 0) {
    style.family = cx::FontFamily::Mono;
  }

  return style;
}

Metrics textMetrics(stl::StringView text, cx::TextStyle style) {
  cx::TextBackend &backend = cx::bricksTextBackend();
  const cx::TextMetrics metrics = backend.metrics(style);

  return Metrics{backend.measure(text, style), metrics.ascent, metrics.descent};
}

void emitText(stl::Vector<Prim> *out, f32 x, f32 baseline, stl::StringView text,
              cx::TextStyle style) {
  if (out == nullptr) {
    return;
  }

  Prim prim;

  prim.kind = Prim::Kind::Text;
  prim.x = x;
  prim.y = baseline;
  prim.style = style;
  prim.text = text;
  out->pushBack(prim);
}

void emitRect(stl::Vector<Prim> *out, f32 x, f32 top, f32 w, f32 h) {
  if (out == nullptr) {
    return;
  }

  Prim prim;

  prim.kind = Prim::Kind::Rect;
  prim.x = x;
  prim.y = top;
  prim.w = w;
  prim.h = h;
  out->pushBack(prim);
}

struct Cmd {
  const char *name;
  const char *text;
  // 0 math symbol, 1 italic symbol (Greek lower case), 2 upright function
  // name, 3 big operator with stackable limits, 4 integral (side scripts),
  // 5 lim-like operator (stacked limits in display).
  u8 kind;
};

constexpr Cmd commands[] = {
    {"alpha", "α", 1},   {"beta", "β", 1},      {"gamma", "γ", 1},
    {"delta", "δ", 1},   {"epsilon", "ε", 1},   {"varepsilon", "ε", 1},
    {"zeta", "ζ", 1},    {"eta", "η", 1},       {"theta", "θ", 1},
    {"vartheta", "ϑ", 1},{"iota", "ι", 1},      {"kappa", "κ", 1},
    {"lambda", "λ", 1},  {"mu", "μ", 1},        {"nu", "ν", 1},
    {"xi", "ξ", 1},      {"pi", "π", 1},        {"varpi", "ϖ", 1},
    {"rho", "ρ", 1},     {"varrho", "ϱ", 1},    {"sigma", "σ", 1},
    {"varsigma", "ς", 1},{"tau", "τ", 1},       {"upsilon", "υ", 1},
    {"phi", "φ", 1},     {"varphi", "φ", 1},    {"chi", "χ", 1},
    {"psi", "ψ", 1},     {"omega", "ω", 1},
    {"Gamma", "Γ", 0},   {"Delta", "Δ", 0},     {"Theta", "Θ", 0},
    {"Lambda", "Λ", 0},  {"Xi", "Ξ", 0},        {"Pi", "Π", 0},
    {"Sigma", "Σ", 0},   {"Upsilon", "Υ", 0},   {"Phi", "Φ", 0},
    {"Psi", "Ψ", 0},     {"Omega", "Ω", 0},
    {"times", "×", 0},   {"div", "÷", 0},       {"cdot", "·", 0},
    {"cdots", "⋯", 0},   {"ldots", "…", 0},     {"dots", "…", 0},
    {"pm", "±", 0},      {"mp", "∓", 0},        {"ast", "∗", 0},
    {"star", "⋆", 0},    {"circ", "∘", 0},      {"bullet", "•", 0},
    {"le", "≤", 0},      {"leq", "≤", 0},       {"ge", "≥", 0},
    {"geq", "≥", 0},     {"ne", "≠", 0},        {"neq", "≠", 0},
    {"approx", "≈", 0},  {"equiv", "≡", 0},     {"sim", "∼", 0},
    {"simeq", "≃", 0},   {"propto", "∝", 0},    {"to", "→", 0},
    {"rightarrow", "→", 0}, {"leftarrow", "←", 0},
    {"leftrightarrow", "↔", 0}, {"Rightarrow", "⇒", 0},
    {"Leftarrow", "⇐", 0}, {"Leftrightarrow", "⇔", 0},
    {"implies", "⇒", 0}, {"iff", "⇔", 0},       {"mapsto", "↦", 0},
    {"infty", "∞", 0},   {"partial", "∂", 0},   {"nabla", "∇", 0},
    {"forall", "∀", 0},  {"exists", "∃", 0},    {"in", "∈", 0},
    {"notin", "∉", 0},   {"ni", "∋", 0},        {"subset", "⊂", 0},
    {"subseteq", "⊆", 0}, {"supset", "⊃", 0},   {"supseteq", "⊇", 0},
    {"cup", "∪", 0},     {"cap", "∩", 0},       {"setminus", "∖", 0},
    {"emptyset", "∅", 0}, {"varnothing", "∅", 0}, {"angle", "∠", 0},
    {"perp", "⊥", 0},    {"parallel", "∥", 0},  {"langle", "⟨", 0},
    {"rangle", "⟩", 0},  {"lfloor", "⌊", 0},    {"rfloor", "⌋", 0},
    {"lceil", "⌈", 0},   {"rceil", "⌉", 0},     {"prime", "′", 0},
    {"therefore", "∴", 0}, {"because", "∵", 0},
    {"sin", "sin", 2},   {"cos", "cos", 2},     {"tan", "tan", 2},
    {"cot", "cot", 2},   {"sec", "sec", 2},     {"csc", "csc", 2},
    {"arcsin", "arcsin", 2}, {"arccos", "arccos", 2},
    {"arctan", "arctan", 2}, {"sinh", "sinh", 2}, {"cosh", "cosh", 2},
    {"tanh", "tanh", 2}, {"coth", "coth", 2},   {"log", "log", 2},
    {"ln", "ln", 2},     {"lg", "lg", 2},       {"exp", "exp", 2},
    {"det", "det", 2},   {"dim", "dim", 2},     {"ker", "ker", 2},
    {"deg", "deg", 2},   {"gcd", "gcd", 2},     {"hom", "hom", 2},
    {"arg", "arg", 2},   {"mod", "mod", 2},
    {"sum", "∑", 3},     {"prod", "∏", 3},      {"coprod", "∐", 3},
    {"bigcup", "⋃", 3},  {"bigcap", "⋂", 3},
    {"int", "∫", 4},     {"iint", "∬", 4},      {"iiint", "∭", 4},
    {"oint", "∮", 4},
    {"lim", "lim", 5},   {"max", "max", 5},     {"min", "min", 5},
    {"sup", "sup", 5},   {"inf", "inf", 5},     {"limsup", "lim sup", 5},
    {"liminf", "lim inf", 5},
};

const Cmd *findCommand(stl::StringView name) {
  for (const Cmd &command : commands) {
    if (name == stl::StringView(command.name)) {
      return &command;
    }
  }

  return nullptr;
}

bool isLetter(u8 c) {
  return (c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z');
}

bool isDigit(u8 c) {
  return c >= u8'0' && c <= u8'9';
}

u8 classifySymbol(stl::StringView text) {
  const char *relations[] = {"≤", "≥", "≠", "≈", "≡", "∼", "≃", "∝", "→",
                             "←", "↔", "⇒", "⇐", "⇔", "↦", "∈", "∉", "∋",
                             "⊂", "⊆", "⊃", "⊇", "⊥", "∥"};
  const char *binaries[] = {"×", "÷", "·", "±", "∓", "∗", "∪", "∩", "∖",
                            "∘", "+", "−", "=", "<", ">"};

  for (const char *relation : relations) {
    if (text == stl::StringView(relation)) {
      return fRelation;
    }
  }
  for (const char *binary : binaries) {
    if (text == stl::StringView(binary)) {
      return fBinary;
    }
  }

  return 0;
}

bool delimiterForName(stl::StringView name, stl::StringView &out) {
  if (name == stl::StringView("langle")) {
    out = stl::StringView(u8"⟨");
  } else if (name == stl::StringView("rangle")) {
    out = stl::StringView(u8"⟩");
  } else if (name == stl::StringView("lfloor")) {
    out = stl::StringView(u8"⌊");
  } else if (name == stl::StringView("rfloor")) {
    out = stl::StringView(u8"⌋");
  } else if (name == stl::StringView("lceil")) {
    out = stl::StringView(u8"⌈");
  } else if (name == stl::StringView("rceil")) {
    out = stl::StringView(u8"⌉");
  } else if (name == stl::StringView("vert")) {
    out = stl::StringView(u8"|");
  } else if (name == stl::StringView("lvert")) {
    out = stl::StringView(u8"|");
  } else if (name == stl::StringView("rvert")) {
    out = stl::StringView(u8"|");
  } else if (name == stl::StringView("Vert")) {
    out = stl::StringView(u8"‖");
  } else if (name == stl::StringView("lVert")) {
    out = stl::StringView(u8"‖");
  } else if (name == stl::StringView("rVert")) {
    out = stl::StringView(u8"‖");
  } else if (name == stl::StringView("backslash")) {
    out = stl::StringView(u8"\\");
  } else if (name == stl::StringView("{")) {
    out = stl::StringView(u8"{");
  } else if (name == stl::StringView("}")) {
    out = stl::StringView(u8"}");
  } else if (name == stl::StringView("|")) {
    out = stl::StringView(u8"‖");
  } else {
    return false;
  }

  return true;
}

struct Parser {
  stl::StringView src{};
  size_t pos = 0;
  bool ok = true;
  bool display = false;
  bool singleToken = false;
  u32 stop = 0;

  stl::Vector<Node> nodes{};
  stl::Vector<u32> kids{};

  enum : u32 {
    StopBrace = 1,
    StopBracket = 2,
    StopAmp = 4,
    StopRow = 8,
    StopEnd = 16,
    StopRight = 32,
  };

  bool eof() const noexcept { return pos >= src.length(); }

  u8 peek(size_t ahead = 0) const noexcept {
    return pos + ahead < src.length() ? src[pos + ahead] : u8(0);
  }

  stl::StringView slice(size_t from, size_t to) const noexcept {
    return stl::StringView(src.data() + from, to - from);
  }

  void skipSpaces() noexcept {
    while (!eof()) {
      const u8 c = peek();

      if (c != u8' ' && c != u8'\t' && c != u8'\n' && c != u8'\r') {
        break;
      }
      ++pos;
    }
  }

  bool commandAt(size_t at, stl::StringView name) const noexcept {
    if (at >= src.length() || src[at] != u8'\\') {
      return false;
    }
    if (at + 1 + name.length() > src.length()) {
      return false;
    }
    for (size_t i = 0; i < name.length(); ++i) {
      if (src[at + 1 + i] != name[i]) {
        return false;
      }
    }
    const size_t after = at + 1 + name.length();

    return after >= src.length() || !isLetter(src[after]);
  }

  u32 addNode(Node node) noexcept {
    nodes.pushBack(node);

    return static_cast<u32>(nodes.length() - 1);
  }

  u32 emptyRow() noexcept {
    Node node;

    node.kind = NodeKind::Row;

    return addNode(node);
  }

  u32 rowOf(stl::Vector<u32> &children) noexcept {
    Node node;

    node.kind = NodeKind::Row;
    node.first = static_cast<u32>(kids.length());
    node.count = static_cast<u32>(children.length());

    for (size_t i = 0; i < children.length(); ++i) {
      kids.pushBack(children[i]);
    }

    return addNode(node);
  }

  u32 symbol(stl::StringView text, u8 flags) noexcept {
    Node node;

    node.kind = NodeKind::Symbol;
    node.text = text;
    node.flags = flags;

    return addNode(node);
  }

  u32 space(f32 em) noexcept {
    Node node;

    node.kind = NodeKind::Space;
    node.extra = em;

    return addNode(node);
  }

  bool rawGroup(stl::StringView &out) noexcept {
    skipSpaces();
    if (peek() != u8'{') {
      ok = false;
      return false;
    }

    ++pos;

    const size_t start = pos;
    int depth = 1;

    while (!eof()) {
      const u8 c = peek();

      if (c == u8'{') {
        ++depth;
      } else if (c == u8'}') {
        --depth;
        if (depth == 0) {
          out = slice(start, pos);
          ++pos;
          return true;
        }
      }
      ++pos;
    }

    ok = false;
    return false;
  }

  bool readDelimiter(stl::StringView &out) noexcept {
    skipSpaces();
    if (eof()) {
      ok = false;
      return false;
    }

    if (peek() == u8'\\') {
      ++pos;
      if (eof()) {
        ok = false;
        return false;
      }
      if (isLetter(peek())) {
        const size_t start = pos;

        while (!eof() && isLetter(peek())) {
          ++pos;
        }
        if (!delimiterForName(slice(start, pos), out)) {
          ok = false;
          return false;
        }

        return true;
      }

      const u8 c = peek();

      ++pos;
      if (c == u8'{') {
        out = stl::StringView(u8"{");
      } else if (c == u8'}') {
        out = stl::StringView(u8"}");
      } else if (c == u8'|') {
        out = stl::StringView(u8"‖");
      } else {
        out = slice(pos - 1, pos);
      }

      return true;
    }

    const u8 c = peek();

    ++pos;
    if (c == u8'.') {
      out = stl::StringView{};
    } else {
      out = slice(pos - 1, pos);
    }

    return true;
  }

  u32 parseExpression() noexcept {
    stl::Vector<u32> children{};

    while (ok) {
      skipSpaces();
      if (eof()) {
        break;
      }

      const u8 c = peek();

      if (c == u8'}') {
        if ((stop & StopBrace) != 0) {
          break;
        }
        ok = false;
        break;
      }
      if (c == u8']' && (stop & StopBracket) != 0) {
        break;
      }
      if (c == u8'&') {
        if ((stop & StopAmp) != 0) {
          break;
        }
        ok = false;
        break;
      }
      if (c == u8'\\' && peek(1) == u8'\\') {
        if ((stop & StopRow) != 0) {
          break;
        }
        ok = false;
        break;
      }
      if (commandAt(pos, stl::StringView("end"))) {
        if ((stop & StopEnd) != 0) {
          break;
        }
        ok = false;
        break;
      }
      if (commandAt(pos, stl::StringView("right"))) {
        if ((stop & StopRight) != 0) {
          break;
        }
        ok = false;
        break;
      }

      const u32 child = parseAtom();

      if (!ok) {
        break;
      }
      children.pushBack(child);
    }

    return rowOf(children);
  }

  u32 parseArg() noexcept {
    skipSpaces();
    if (eof()) {
      ok = false;
      return emptyRow();
    }

    if (peek() == u8'{') {
      return parsePrimary();
    }

    const bool saved = singleToken;

    singleToken = true;
    const u32 result = parsePrimary();

    singleToken = saved;

    return result;
  }

  u32 parseEnvironment(stl::StringView env) noexcept {
    u8 flags = 0;
    bool known = true;

    if (env == stl::StringView("matrix")) {
      flags = 0;
    } else if (env == stl::StringView("pmatrix")) {
      flags = 1;
    } else if (env == stl::StringView("bmatrix")) {
      flags = 2;
    } else if (env == stl::StringView("Bmatrix")) {
      flags = 3;
    } else if (env == stl::StringView("vmatrix")) {
      flags = 4;
    } else if (env == stl::StringView("Vmatrix")) {
      flags = 5;
    } else if (env == stl::StringView("cases")) {
      flags = 6 | mLeft;
    } else if (env == stl::StringView("aligned") ||
               env == stl::StringView("aligned*") ||
               env == stl::StringView("align") ||
               env == stl::StringView("align*")) {
      flags = mAligned;
    } else {
      known = false;
    }

    if (!known) {
      ok = false;
      return emptyRow();
    }

    stl::Vector<u32> cells{};
    u32 cols = 0;
    size_t rowStart = 0;

    while (ok) {
      const u32 savedStop = stop;

      stop = StopAmp | StopRow | StopEnd;

      const u32 cell = parseExpression();

      stop = savedStop;

      if (!ok) {
        break;
      }
      cells.pushBack(cell);

      skipSpaces();

      if (peek() == u8'&') {
        ++pos;
        continue;
      }

      if (peek() == u8'\\' && peek(1) == u8'\\') {
        pos += 2;

        const size_t rowCols = cells.length() - rowStart;

        if (rowCols > cols) {
          cols = static_cast<u32>(rowCols);
        }
        rowStart = cells.length();

        // Optional \\[4pt] spacing argument: ignored.
        skipSpaces();
        if (peek() == u8'[') {
          ++pos;
          while (!eof() && peek() != u8']') {
            ++pos;
          }
          if (peek() == u8']') {
            ++pos;
          }
        }
        continue;
      }

      if (commandAt(pos, stl::StringView("end"))) {
        pos += 4;

        stl::StringView closing{};

        if (!rawGroup(closing)) {
          ok = false;
          break;
        }
        if (!(closing == env)) {
          ok = false;
          break;
        }

        const size_t rowCols = cells.length() - rowStart;

        if (rowCols > cols) {
          cols = static_cast<u32>(rowCols);
        }
        break;
      }

      ok = false;
      break;
    }

    if (!ok) {
      return emptyRow();
    }
    if (cells.length() == 0) {
      return emptyRow();
    }
    if (cols == 0) {
      ok = false;
      return emptyRow();
    }

    const size_t rows = (cells.length() + cols - 1) / cols;

    while (cells.length() < rows * cols) {
      cells.pushBack(emptyRow());
    }

    Node node;

    node.kind = NodeKind::Matrix;
    node.first = static_cast<u32>(kids.length());
    node.count = static_cast<u32>(cells.length());
    node.cols = cols;
    node.flags = flags;

    for (size_t i = 0; i < cells.length(); ++i) {
      kids.pushBack(cells[i]);
    }

    return addNode(node);
  }

  u32 parseCommand() noexcept {
    // Assumes peek() == '\\'.
    ++pos;
    if (eof()) {
      ok = false;
      return emptyRow();
    }

    if (!isLetter(peek())) {
      const u8 c = peek();

      ++pos;

      if (c == u8',') {
        return space(0.166f);
      }
      if (c == u8':' || c == u8'>') {
        return space(0.222f);
      }
      if (c == u8';') {
        return space(0.277f);
      }
      if (c == u8'!') {
        return space(-0.166f);
      }
      if (c == u8' ') {
        return space(0.333f);
      }
      if (c == u8'{' || c == u8'}' || c == u8'|' || c == u8'%' ||
          c == u8'$' || c == u8'#' || c == u8'&' || c == u8'_') {
        // Point into the formula source, not a local buffer: Node::text must
        // outlive this call.
        return symbol(slice(pos - 1, pos), fMath);
      }

      ok = false;
      return emptyRow();
    }

    const size_t start = pos;

    while (!eof() && isLetter(peek())) {
      ++pos;
    }

    const stl::StringView name = slice(start, pos);

    if (name == stl::StringView("frac") || name == stl::StringView("dfrac") ||
        name == stl::StringView("tfrac")) {
      Node node;

      node.kind = NodeKind::Frac;
      node.a = parseArg();
      node.b = parseArg();

      return addNode(node);
    }

    if (name == stl::StringView("sqrt")) {
      skipSpaces();

      u32 index = none;

      if (peek() == u8'[') {
        ++pos;

        const u32 savedStop = stop;

        stop |= StopBracket;

        index = parseExpression();
        stop = savedStop;

        skipSpaces();
        if (peek() != u8']') {
          ok = false;
          return emptyRow();
        }
        ++pos;
      }

      Node node;

      node.kind = NodeKind::Sqrt;
      node.a = parseArg();
      node.b = index;

      return addNode(node);
    }

    if (name == stl::StringView("text") || name == stl::StringView("mathrm") ||
        name == stl::StringView("mathit") || name == stl::StringView("mathbf") ||
        name == stl::StringView("mathsf") || name == stl::StringView("mathtt") ||
        name == stl::StringView("operatorname")) {
      stl::StringView text{};

      if (!rawGroup(text)) {
        return emptyRow();
      }

      Node node;

      node.kind = NodeKind::Text;
      node.text = text;

      if (name == stl::StringView("mathit")) {
        node.flags = fItalic;
      } else if (name == stl::StringView("mathbf")) {
        node.flags = fBold;
      } else if (name == stl::StringView("mathtt")) {
        node.flags = fMono;
      }

      return addNode(node);
    }

    if (name == stl::StringView("begin")) {
      stl::StringView env{};

      if (!rawGroup(env)) {
        return emptyRow();
      }

      return parseEnvironment(env);
    }

    if (name == stl::StringView("left")) {
      stl::StringView left{};

      if (!readDelimiter(left)) {
        return emptyRow();
      }

      const u32 savedStop = stop;

      stop |= StopRight;

      const u32 body = parseExpression();

      stop = savedStop;

      if (!ok) {
        return body;
      }

      skipSpaces();
      if (!commandAt(pos, stl::StringView("right"))) {
        ok = false;
        return body;
      }
      pos += 6;

      stl::StringView right{};

      if (!readDelimiter(right)) {
        return body;
      }

      Node node;

      node.kind = NodeKind::Delimited;
      node.a = body;
      node.text = left;
      node.text2 = right;

      return addNode(node);
    }

    if (name == stl::StringView("quad")) {
      return space(1.0f);
    }
    if (name == stl::StringView("qquad")) {
      return space(2.0f);
    }

    if (name == stl::StringView("displaystyle") ||
        name == stl::StringView("textstyle") ||
        name == stl::StringView("scriptstyle")) {
      return emptyRow();
    }

    if (name == stl::StringView("end")) {
      ok = false;
      return emptyRow();
    }

    const Cmd *command = findCommand(name);

    if (command == nullptr) {
      ok = false;
      return emptyRow();
    }

    if (command->kind == 2) {
      // Function names take a thin space after them, like TeX does for
      // \sin x and \log n; scripts still attach to the whole name.
      stl::Vector<u32> children{};

      children.pushBack(symbol(stl::StringView(command->text), 0));
      children.pushBack(space(0.166f));

      return rowOf(children);
    }

    if (command->kind == 3 || command->kind == 4 || command->kind == 5) {
      Node node;

      node.kind = NodeKind::Op;
      node.text = stl::StringView(command->text);
      node.flags = command->kind;

      return addNode(node);
    }

    u8 flags = 0;

    if (command->kind == 1) {
      flags = fItalic;
    } else if (command->kind == 0) {
      flags = fMath | classifySymbol(stl::StringView(command->text));
    }

    return symbol(stl::StringView(command->text), flags);
  }

  u32 parsePrimary() noexcept {
    skipSpaces();
    if (eof()) {
      ok = false;
      return emptyRow();
    }

    const u8 c = peek();

    if (c == u8'{') {
      ++pos;

      const u32 savedStop = stop;

      stop = StopBrace;

      const u32 inner = parseExpression();

      stop = savedStop;

      if (!ok) {
        return inner;
      }
      if (peek() != u8'}') {
        ok = false;
        return inner;
      }
      ++pos;

      return inner;
    }

    if (c == u8'}') {
      ok = false;
      return emptyRow();
    }

    if (c == u8'^' || c == u8'_' || c == u8'\'') {
      return emptyRow();
    }

    if (c == u8'\\') {
      return parseCommand();
    }

    if (isLetter(c)) {
      const size_t start = pos;

      if (singleToken) {
        ++pos;
      } else {
        while (!eof() && isLetter(peek())) {
          ++pos;
        }
      }

      return symbol(slice(start, pos), fItalic);
    }

    if (isDigit(c)) {
      const size_t start = pos;

      if (singleToken) {
        ++pos;
      } else {
        while (!eof() &&
               (isDigit(peek()) || (peek() == u8'.' && isDigit(peek(1))))) {
          ++pos;
        }
      }

      return symbol(slice(start, pos), 0);
    }

    if (c >= 0x80) {
      const size_t start = pos;

      ++pos;
      while (!eof() && (peek() & 0xC0) == 0x80) {
        ++pos;
      }

      return symbol(slice(start, pos), 0);
    }

    ++pos;

    switch (c) {
    case u8'-':
      return symbol(stl::StringView(u8"−"), fBinary);
    case u8'*':
      return symbol(stl::StringView(u8"∗"), fBinary);
    case u8'+':
      return symbol(slice(pos - 1, pos), fBinary);
    case u8'=':
    case u8'<':
    case u8'>':
      return symbol(slice(pos - 1, pos), fRelation);
    case u8'/':
    case u8'(':
    case u8')':
    case u8'[':
    case u8']':
    case u8'|':
    case u8',':
    case u8';':
    case u8':':
    case u8'.':
    case u8'!':
    case u8'?':
    case u8'@':
    case u8'~':
      // Point into the formula source: a local buffer would dangle once the
      // parser moves on.
      return symbol(slice(pos - 1, pos), 0);
    default:
      break;
    }

    ok = false;
    return emptyRow();
  }

  u32 attachScripts(u32 base) noexcept {
    u32 sup = none;
    u32 sub = none;

    while (ok) {
      skipSpaces();
      if (eof()) {
        break;
      }

      const u8 c = peek();

      if (c == u8'^') {
        ++pos;
        if (sup != none) {
          ok = false;
          break;
        }
        sup = parseArg();
      } else if (c == u8'_') {
        ++pos;
        if (sub != none) {
          ok = false;
          break;
        }
        sub = parseArg();
      } else if (c == u8'\'') {
        size_t count = 0;

        while (!eof() && peek() == u8'\'') {
          ++pos;
          ++count;
        }

        stl::StringView primes{};

        if (count == 1) {
          primes = stl::StringView(u8"′");
        } else if (count == 2) {
          primes = stl::StringView(u8"″");
        } else {
          primes = stl::StringView(u8"‴");
        }

        const u32 primeNode = symbol(primes, fMath);

        if (sup == none) {
          sup = primeNode;
        } else {
          stl::Vector<u32> both{};

          both.pushBack(sup);
          both.pushBack(primeNode);
          sup = rowOf(both);
        }
      } else {
        break;
      }
    }

    if (sup == none && sub == none) {
      return base;
    }

    Node node;

    node.kind = nodes[base].kind == NodeKind::Op ? NodeKind::Limits
                                                 : NodeKind::Script;
    node.a = base;
    node.b = sup;
    node.c = sub;

    return addNode(node);
  }

  u32 parseAtom() noexcept {
    skipSpaces();

    const u32 base = parsePrimary();

    if (!ok) {
      return base;
    }

    return attachScripts(base);
  }
};

f32 opSize(u8 kind, f32 size, bool display) {
  if (kind == 4) {
    return size * (display ? 1.3f : 1.1f);
  }
  if (kind == 5) {
    return size;
  }

  return size * (display ? 1.4f : 1.1f);
}

Metrics lay(Parser const &parser, u32 index, f32 size, f32 x, f32 baseline,
            bool emit, stl::Vector<Prim> *out) {
  if (index == none) {
    return Metrics{};
  }

  const Node &node = parser.nodes[index];

  switch (node.kind) {
  case NodeKind::Row: {
    f32 pen = 0.0f;
    f32 asc = 0.0f;
    f32 desc = 0.0f;

    const auto atomClass = [&parser](u32 child) noexcept -> u8 {
      if (child == none) {
        return 0;
      }

      const Node &childNode = parser.nodes[child];

      return childNode.kind == NodeKind::Symbol
                 ? static_cast<u8>(childNode.flags & (fBinary | fRelation))
                 : 0;
    };

    for (u32 i = 0; i < node.count; ++i) {
      const u32 child = parser.kids[node.first + i];
      const u8 cls = atomClass(child);
      const u8 nextCls =
          i + 1 < node.count ? atomClass(parser.kids[node.first + i + 1]) : 0xFF;
      const u8 prevCls =
          i > 0 ? atomClass(parser.kids[node.first + i - 1]) : 0xFF;
      f32 before = 0.0f;
      f32 after = 0.0f;

      if ((cls & fRelation) != 0) {
        if (i > 0) {
          before = 0.26f * size;
        }
        if (i + 1 < node.count) {
          after = 0.26f * size;
        }
      } else if ((cls & fBinary) != 0) {
        // Unary signs (at the start, after another operator, or before a
        // closing bracket) stay tight.
        if (i > 0 && prevCls == 0 && i + 1 < node.count && nextCls == 0) {
          before = 0.2f * size;
          after = 0.2f * size;
        }
      }

      pen += before;

      const Metrics m =
          lay(parser, child, size, x + pen, baseline, emit, out);

      pen += m.w + after;
      if (m.asc > asc) {
        asc = m.asc;
      }
      if (m.desc > desc) {
        desc = m.desc;
      }
    }

    return Metrics{pen, asc, desc};
  }
  case NodeKind::Symbol:
  case NodeKind::Text: {
    const cx::TextStyle style = styleOf(node.flags, size);
    const Metrics m = textMetrics(node.text, style);

    emitText(out, x, baseline, node.text, style);

    return m;
  }
  case NodeKind::Space: {
    return Metrics{node.extra * size, 0.0f, 0.0f};
  }
  case NodeKind::Frac: {
    const f32 inner = size * 0.85f;
    const Metrics num = lay(parser, node.a, inner, 0, 0, false, nullptr);
    const Metrics den = lay(parser, node.b, inner, 0, 0, false, nullptr);
    const f32 contentW = num.w > den.w ? num.w : den.w;
    const f32 w = contentW + 4.0f;
    const f32 axis = 0.25f * size;
    const f32 gap = 0.12f * size;
    const f32 ruleY = -axis - 0.5f;
    const f32 numX = x + 2.0f + (contentW - num.w) * 0.5f;
    const f32 denX = x + 2.0f + (contentW - den.w) * 0.5f;
    const f32 numBase = baseline + ruleY - gap - num.desc;
    const f32 denBase = baseline + ruleY + 1.0f + gap + den.asc;

    if (emit) {
      lay(parser, node.a, inner, numX, numBase, true, out);
      lay(parser, node.b, inner, denX, denBase, true, out);
      emitRect(out, x + 1.0f, baseline + ruleY, w - 2.0f, 1.0f);
    }

    const f32 asc = -ruleY + gap + num.desc + num.asc;
    f32 desc = ruleY + 1.0f + gap + den.asc + den.desc;

    if (desc < 0.0f) {
      desc = 0.0f;
    }

    return Metrics{w, asc, desc};
  }
  case NodeKind::Sqrt: {
    const Metrics rad = lay(parser, node.a, size, 0, 0, false, nullptr);
    const Metrics idx = node.b != none
                            ? lay(parser, node.b, size * 0.65f, 0, 0, false, nullptr)
                            : Metrics{};
    const cx::TextStyle baseStyle = styleOf(fMath, size);
    const Metrics baseGlyph = textMetrics(stl::StringView(u8"√"), baseStyle);
    f32 h0 = baseGlyph.asc + baseGlyph.desc;

    if (h0 <= 0.0f) {
      h0 = size;
    }

    const f32 ruleTop = -rad.asc - 2.0f;
    const f32 targetH = -ruleTop + rad.desc + 2.0f;
    const f32 scale = targetH > h0 ? targetH / h0 : 1.0f;
    const cx::TextStyle bigStyle = styleOf(fMath, size * scale);
    const Metrics glyph = textMetrics(stl::StringView(u8"√"), bigStyle);
    const f32 idxW = node.b != none ? idx.w + 1.5f : 0.0f;
    const f32 radBase = baseline + ruleTop + glyph.asc;
    const f32 w = idxW + glyph.w + rad.w + 1.0f;

    if (emit) {
      if (node.b != none) {
        lay(parser, node.b, size * 0.65f, x, baseline - 0.22f * size, true,
            out);
      }
      emitText(out, x + idxW, radBase, stl::StringView(u8"√"), bigStyle);
      emitRect(out, x + idxW + glyph.w - 0.5f, baseline + ruleTop, rad.w + 2.0f,
               1.0f);
      lay(parser, node.a, size, x + idxW + glyph.w, baseline, true, out);
    }

    const f32 asc = (-ruleTop + 1.0f) > rad.asc ? (-ruleTop + 1.0f) : rad.asc;
    f32 desc = ruleTop + glyph.asc + glyph.desc;

    if (rad.desc > desc) {
      desc = rad.desc;
    }
    if (desc < 0.0f) {
      desc = 0.0f;
    }

    return Metrics{w, asc, desc};
  }
  case NodeKind::Script:
  case NodeKind::Limits: {
    const bool isLimits = node.kind == NodeKind::Limits;
    bool stacked = false;

    if (isLimits) {
      const Node &baseNode = parser.nodes[node.a];

      // Indices and sums stack their limits in display style, lim-like
      // operators do too; integrals keep them on the side.
      stacked = parser.display &&
                (baseNode.flags == 0 || baseNode.flags == 2);
    }

    if (!stacked) {
      const Metrics base = lay(parser, node.a, size, 0, 0, false, nullptr);
      const f32 scriptSize = size * 0.72f;
      const Metrics sup =
          node.b != none
              ? lay(parser, node.b, scriptSize, 0, 0, false, nullptr)
              : Metrics{};
      const Metrics sub =
          node.c != none
              ? lay(parser, node.c, scriptSize, 0, 0, false, nullptr)
              : Metrics{};
      const f32 supShift = 0.3f * size + sup.desc;
      const f32 subShift = sub.asc + 0.08f * size;
      const f32 scriptW = sup.w > sub.w ? sup.w : sub.w;
      const f32 w = base.w + (scriptW > 0.0f ? scriptW + 1.0f : 0.0f);
      const f32 asc =
          sup.w > 0.0f || node.b != none ? supShift + sup.asc : 0.0f;
      const f32 desc =
          node.c != none ? subShift + sub.desc : 0.0f;

      if (emit) {
        lay(parser, node.a, size, x, baseline, true, out);
        if (node.b != none) {
          lay(parser, node.b, scriptSize, x + base.w + 1.0f,
              baseline - supShift, true, out);
        }
        if (node.c != none) {
          lay(parser, node.c, scriptSize, x + base.w + 1.0f,
              baseline + subShift, true, out);
        }
      }

      return Metrics{w, asc > base.asc ? asc : base.asc,
                     desc > base.desc ? desc : base.desc};
    }

    const Metrics base = lay(parser, node.a, size, 0, 0, false, nullptr);
    const f32 limitSize = size * 0.7f;
    const Metrics up = node.b != none
                           ? lay(parser, node.b, limitSize, 0, 0, false, nullptr)
                           : Metrics{};
    const Metrics low = node.c != none
                            ? lay(parser, node.c, limitSize, 0, 0, false, nullptr)
                            : Metrics{};
    const f32 gap = 0.14f * size;
    const f32 upShift = -(base.asc + gap + up.desc);
    const f32 lowShift = base.desc + gap + low.asc;
    f32 w = base.w;

    if (up.w > w) {
      w = up.w;
    }
    if (low.w > w) {
      w = low.w;
    }

    f32 asc = base.asc;
    f32 desc = base.desc;

    if (node.b != none) {
      const f32 upAsc = base.asc + gap + up.desc + up.asc;

      if (upAsc > asc) {
        asc = upAsc;
      }
    }
    if (node.c != none) {
      const f32 lowDesc = base.desc + gap + low.asc + low.desc;

      if (lowDesc > desc) {
        desc = lowDesc;
      }
    }

    if (emit) {
      lay(parser, node.a, size, x + (w - base.w) * 0.5f, baseline, true, out);
      if (node.b != none) {
        lay(parser, node.b, limitSize, x + (w - up.w) * 0.5f,
            baseline + upShift, true, out);
      }
      if (node.c != none) {
        lay(parser, node.c, limitSize, x + (w - low.w) * 0.5f,
            baseline + lowShift, true, out);
      }
    }

    return Metrics{w, asc, desc};
  }
  case NodeKind::Op: {
    const f32 drawnSize = opSize(node.flags, size, parser.display);
    const cx::TextStyle style = styleOf(fMath, drawnSize);
    const Metrics m = textMetrics(node.text, style);

    emitText(out, x, baseline, node.text, style);

    return m;
  }
  case NodeKind::Matrix: {
    const u32 cols = node.cols;

    if (cols == 0 || node.count == 0) {
      return Metrics{};
    }

    const u32 rows = node.count / cols;
    const f32 cellSize = size * 0.9f;
    stl::Vector<f32> colW{};
    stl::Vector<f32> rowAsc{};
    stl::Vector<f32> rowDesc{};

    for (u32 c = 0; c < cols; ++c) {
      colW.pushBack(0.0f);
    }
    for (u32 r = 0; r < rows; ++r) {
      rowAsc.pushBack(0.0f);
      rowDesc.pushBack(0.0f);
    }

    for (u32 r = 0; r < rows; ++r) {
      for (u32 c = 0; c < cols; ++c) {
        const u32 cell = parser.kids[node.first + r * cols + c];

        if (cell == none) {
          continue;
        }

        const Metrics m = lay(parser, cell, cellSize, 0, 0, false, nullptr);

        if (m.w > colW[c]) {
          colW.mut(c) = m.w;
        }
        if (m.asc > rowAsc[r]) {
          rowAsc.mut(r) = m.asc;
        }
        if (m.desc > rowDesc[r]) {
          rowDesc.mut(r) = m.desc;
        }
      }
    }

    const bool aligned = (node.flags & mAligned) != 0;
    const bool left = (node.flags & mLeft) != 0;
    const f32 pairGap = 0.6f * size;
    const f32 colGap = 0.5f * size;
    const f32 rowGap = 0.35f * size;
    stl::Vector<f32> colX{};

    for (u32 c = 0; c < cols; ++c) {
      colX.pushBack(0.0f);
    }

    f32 contentW = 0.0f;

    if (aligned) {
      f32 cursor = 0.0f;

      for (u32 c = 0; c < cols; c += 2) {
        colX.mut(c) = cursor;

        if (c + 1 < cols) {
          colX.mut(c + 1) = cursor + colW[c];
          cursor += colW[c] + colW[c + 1];

          if (c + 2 < cols) {
            cursor += pairGap;
          }
        } else {
          cursor += colW[c];
        }
      }
      contentW = cursor;
    } else {
      f32 cursor = 0.0f;

      for (u32 c = 0; c < cols; ++c) {
        colX.mut(c) = cursor;
        cursor += colW[c];
        if (c + 1 < cols) {
          cursor += colGap;
        }
      }
      contentW = cursor;
    }

    f32 totalH = 0.0f;

    for (u32 r = 0; r < rows; ++r) {
      totalH += rowAsc[r] + rowDesc[r];
      if (r + 1 < rows) {
        totalH += rowGap;
      }
    }

    const f32 axis = 0.25f * size;
    const f32 center = -axis;
    const f32 top = center - totalH * 0.5f;
    const u8 delim = node.flags & 0x07;
    stl::StringView leftDelim{};
    stl::StringView rightDelim{};

    switch (delim) {
    case 1:
      leftDelim = stl::StringView(u8"(");
      rightDelim = stl::StringView(u8")");
      break;
    case 2:
      leftDelim = stl::StringView(u8"[");
      rightDelim = stl::StringView(u8"]");
      break;
    case 3:
      leftDelim = stl::StringView(u8"{");
      rightDelim = stl::StringView(u8"}");
      break;
    case 4:
      leftDelim = stl::StringView(u8"|");
      rightDelim = stl::StringView(u8"|");
      break;
    case 5:
      leftDelim = stl::StringView(u8"‖");
      rightDelim = stl::StringView(u8"‖");
      break;
    case 6:
      leftDelim = stl::StringView(u8"{");
      break;
    default:
      break;
    }

    f32 leftW = 0.0f;
    f32 rightW = 0.0f;
    f32 delimSize = size;
    f32 delimBase = 0.0f;
    const bool hasDelims = delim != 0;
    cx::TextStyle delimStyle = styleOf(fMath, size);

    if (hasDelims) {
      const stl::StringView probe =
          leftDelim.empty() ? stl::StringView(u8"(") : leftDelim;
      const Metrics baseGlyph = textMetrics(probe, styleOf(fMath, size));
      f32 h0 = baseGlyph.asc + baseGlyph.desc;

      if (h0 <= 0.0f) {
        h0 = size;
      }

      const f32 target = totalH + 4.0f;
      const f32 scale = target > h0 ? target / h0 : 1.0f;

      delimSize = size * scale;
      delimStyle = styleOf(fMath, delimSize);

      if (!leftDelim.empty()) {
        leftW = textMetrics(leftDelim, delimStyle).w;
      }
      if (!rightDelim.empty()) {
        rightW = textMetrics(rightDelim, delimStyle).w;
      }

      const cx::TextMetrics dm = cx::bricksTextBackend().metrics(delimStyle);

      delimBase = center + (dm.ascent - dm.descent) * 0.5f;
    }

    const f32 gap = 2.0f;
    f32 contentX = 0.0f;

    if (!leftDelim.empty()) {
      contentX += leftW + gap;
    }

    const f32 w = contentX + contentW +
                  (!rightDelim.empty() ? gap + rightW : 0.0f);
    f32 asc = -top;
    f32 desc = top + totalH;

    if (hasDelims) {
      const cx::TextMetrics dm = cx::bricksTextBackend().metrics(delimStyle);
      const f32 delimAsc = -(delimBase - dm.ascent);

      if (delimAsc > asc) {
        asc = delimAsc;
      }

      const f32 delimDesc = delimBase + dm.descent;

      if (delimDesc > desc) {
        desc = delimDesc;
      }
    }
    if (desc < 0.0f) {
      desc = 0.0f;
    }

    if (emit) {
      const f32 originX = x;
      f32 pen = originX;

      if (!leftDelim.empty()) {
        emitText(out, pen, baseline + delimBase, leftDelim, delimStyle);
        pen += leftW + gap;
      }

      f32 rowTop = top;

      for (u32 r = 0; r < rows; ++r) {
        const f32 rowBase = baseline + rowTop + rowAsc[r];

        for (u32 c = 0; c < cols; ++c) {
          const u32 cell = parser.kids[node.first + r * cols + c];

          if (cell == none) {
            continue;
          }

          const Metrics cm =
              lay(parser, cell, cellSize, 0, 0, false, nullptr);
          f32 cellX = 0.0f;

          if (aligned) {
            if ((c & 1) == 0) {
              cellX = colX[c] + colW[c] - cm.w;
            } else {
              cellX = colX[c];
            }
          } else if (left) {
            cellX = colX[c];
          } else {
            cellX = colX[c] + (colW[c] - cm.w) * 0.5f;
          }

          lay(parser, cell, cellSize, originX + contentX + cellX, rowBase,
              true, out);
        }

        rowTop += rowAsc[r] + rowDesc[r];
        if (r + 1 < rows) {
          rowTop += rowGap;
        }
      }

      if (!rightDelim.empty()) {
        emitText(out, originX + contentX + contentW + gap,
                 baseline + delimBase, rightDelim, delimStyle);
      }
    }

    return Metrics{w, asc, desc};
  }
  case NodeKind::Delimited: {
    const Metrics body = lay(parser, node.a, size, 0, 0, false, nullptr);
    const bool hasLeft = !node.text.empty();
    const bool hasRight = !node.text2.empty();

    if (!hasLeft && !hasRight) {
      return lay(parser, node.a, size, x, baseline, emit, out);
    }

    const f32 gap = 2.0f;
    const f32 target = body.asc + body.desc + 4.0f;
    const stl::StringView probe =
        hasLeft ? node.text : node.text2;
    const Metrics baseGlyph = textMetrics(probe, styleOf(fMath, size));
    f32 h0 = baseGlyph.asc + baseGlyph.desc;

    if (h0 <= 0.0f) {
      h0 = size;
    }

    const f32 scale = target > h0 ? target / h0 : 1.0f;
    const cx::TextStyle delimStyle = styleOf(fMath, size * scale);
    const cx::TextMetrics dm = cx::bricksTextBackend().metrics(delimStyle);
    const f32 leftW = hasLeft ? textMetrics(node.text, delimStyle).w : 0.0f;
    const f32 rightW = hasRight ? textMetrics(node.text2, delimStyle).w : 0.0f;
    const f32 center = (body.desc - body.asc) * 0.5f;
    const f32 delimBase = center + (dm.ascent - dm.descent) * 0.5f;
    const f32 w = (hasLeft ? leftW + gap : 0.0f) + body.w +
                  (hasRight ? gap + rightW : 0.0f);
    f32 asc = body.asc;
    f32 desc = body.desc;

    if (hasLeft || hasRight) {
      const f32 delimAsc = -(delimBase - dm.ascent);
      const f32 delimDesc = delimBase + dm.descent;

      if (delimAsc > asc) {
        asc = delimAsc;
      }
      if (delimDesc > desc) {
        desc = delimDesc;
      }
    }

    if (emit) {
      f32 pen = x;

      if (hasLeft) {
        emitText(out, pen, baseline + delimBase, node.text, delimStyle);
        pen += leftW + gap;
      }

      lay(parser, node.a, size, pen, baseline, true, out);
      pen += body.w;

      if (hasRight) {
        emitText(out, pen + gap, baseline + delimBase, node.text2, delimStyle);
      }
    }

    return Metrics{w, asc, desc < 0.0f ? 0.0f : desc};
  }
  }

  return Metrics{};
}

} // namespace
} // namespace chattex

chattex::Result chattex::layout(stl::StringView formula, f32 baseSize,
                                bool display) noexcept {
  Result result;

  if (formula.length() == 0) {
    return result;
  }

  Parser parser;

  parser.src = formula;
  parser.display = display;

  const u32 root = parser.parseExpression();

  if (!parser.ok) {
    return result;
  }

  parser.skipSpaces();
  if (!parser.eof()) {
    return result;
  }

  const Metrics metrics =
      chattex::lay(parser, root, baseSize, 0.0f, 0.0f, true, &result.prims);

  result.width = metrics.w;
  result.ascent = metrics.asc;
  result.descent = metrics.desc;
  result.ok = true;

  return result;
}
