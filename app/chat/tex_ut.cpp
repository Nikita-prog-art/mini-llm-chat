#include <app/chat/tex.h>

#include <mol/bricks/theme.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
const chattex::Prim *findPrim(const chattex::Result &result,
                              StringView text) {
  for (size_t i = 0; i < result.prims.length(); ++i) {
    const chattex::Prim &prim = result.prims[i];

    if (prim.kind == chattex::Prim::Kind::Text && prim.text == text) {
      return &prim;
    }
  }

  return nullptr;
}

size_t countRects(const chattex::Result &result) {
  size_t count = 0;

  for (size_t i = 0; i < result.prims.length(); ++i) {
    if (result.prims[i].kind == chattex::Prim::Kind::Rect) {
      ++count;
    }
  }

  return count;
}
} // namespace

STD_TEST_SUITE(ChatTex) {
  STD_TEST(FractionsStackAndDrawRule) {
    const chattex::Result frac = chattex::layout(StringView(u8"\\frac{a}{b}"), 16.0f, false);

    STD_INSIST(frac.ok);
    STD_INSIST(frac.width > 0.0f);
    STD_INSIST(frac.ascent > 0.0f);
    STD_INSIST(frac.descent > 0.0f);

    const chattex::Prim *a = findPrim(frac, StringView(u8"a"));
    const chattex::Prim *b = findPrim(frac, StringView(u8"b"));

    STD_INSIST(a != nullptr);
    STD_INSIST(b != nullptr);
    STD_INSIST(a->y < b->y);
    STD_INSIST(a->style.size < 16.0f);
    STD_INSIST(countRects(frac) == 1);

    bool ruleBetween = false;

    for (size_t i = 0; i < frac.prims.length(); ++i) {
      const chattex::Prim &prim = frac.prims[i];

      if (prim.kind == chattex::Prim::Kind::Rect && prim.y > a->y &&
          prim.y < b->y && prim.h == 1.0f) {
        ruleBetween = true;
      }
    }

    STD_INSIST(ruleBetween);
  }

  STD_TEST(UnsupportedInputFailsInsteadOfHalfDrawing) {
    STD_INSIST(!chattex::layout(StringView(u8"\\unknown{x}"), 16.0f, false).ok);
    STD_INSIST(!chattex::layout(StringView(u8"\\begin{weird}a\\end{weird}"), 16.0f, false).ok);
    STD_INSIST(!chattex::layout(StringView(u8"{a"), 16.0f, false).ok);
    STD_INSIST(!chattex::layout(StringView(u8"x^"), 16.0f, false).ok);
  }

  STD_TEST(ScriptsAndRoots) {
    const chattex::Result scripts = chattex::layout(StringView(u8"x^2_1"), 16.0f, false);

    STD_INSIST(scripts.ok);

    const chattex::Prim *x = findPrim(scripts, StringView(u8"x"));
    const chattex::Prim *sup = findPrim(scripts, StringView(u8"2"));
    const chattex::Prim *sub = findPrim(scripts, StringView(u8"1"));

    STD_INSIST(x != nullptr);
    STD_INSIST(sup != nullptr);
    STD_INSIST(sub != nullptr);
    STD_INSIST(sup->style.size < x->style.size);
    STD_INSIST(sub->style.size < x->style.size);
    STD_INSIST(sup->y < x->y);
    STD_INSIST(sub->y > x->y);

    const chattex::Result root = chattex::layout(StringView(u8"\\sqrt{x}"), 16.0f, false);

    STD_INSIST(root.ok);
    STD_INSIST(root.prims.length() >= 3);
    STD_INSIST(findPrim(root, StringView(u8"\xE2\x88\x9A")) != nullptr); // √
    STD_INSIST(findPrim(root, StringView(u8"x")) != nullptr);
    STD_INSIST(countRects(root) >= 1);
  }

  STD_TEST(SumsStackInDisplayAndStaySideInline) {
    const chattex::Result display =
        chattex::layout(StringView(u8"\\sum_{i=1}^{n} x"), 16.0f, true);

    STD_INSIST(display.ok);

    const chattex::Prim *sum = findPrim(display, StringView(u8"\xE2\x88\x91")); // ∑
    const chattex::Prim *upper = findPrim(display, StringView(u8"n"));
    const chattex::Prim *lowerI = findPrim(display, StringView(u8"i"));

    STD_INSIST(sum != nullptr);
    STD_INSIST(upper != nullptr);
    STD_INSIST(lowerI != nullptr);
    STD_INSIST(upper->y < sum->y);
    STD_INSIST(lowerI->y > sum->y);
    STD_INSIST(upper->style.size < 16.0f);

    const chattex::Result inlineMath =
        chattex::layout(StringView(u8"\\sum_{i=1}^{n} x"), 16.0f, false);

    STD_INSIST(inlineMath.ok);

    const chattex::Prim *inlineSum = findPrim(inlineMath, StringView(u8"\xE2\x88\x91"));
    const chattex::Prim *inlineUpper = findPrim(inlineMath, StringView(u8"n"));
    const chattex::Prim *inlineLower = findPrim(inlineMath, StringView(u8"i"));

    STD_INSIST(inlineSum != nullptr);
    STD_INSIST(inlineUpper != nullptr);
    STD_INSIST(inlineLower != nullptr);
    STD_INSIST(inlineUpper->x > inlineSum->x);
    STD_INSIST(inlineLower->x > inlineSum->x);
  }

  STD_TEST(MatricesPlaceCellsAndDelimiters) {
    const chattex::Result mat = chattex::layout(
        StringView(u8"\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}"), 16.0f,
        true);

    STD_INSIST(mat.ok);

    const chattex::Prim *a = findPrim(mat, StringView(u8"a"));
    const chattex::Prim *b = findPrim(mat, StringView(u8"b"));
    const chattex::Prim *c = findPrim(mat, StringView(u8"c"));
    const chattex::Prim *d = findPrim(mat, StringView(u8"d"));
    const chattex::Prim *left = findPrim(mat, StringView(u8"("));
    const chattex::Prim *right = findPrim(mat, StringView(u8")"));

    STD_INSIST(a != nullptr && b != nullptr && c != nullptr && d != nullptr);
    STD_INSIST(left != nullptr && right != nullptr);
    STD_INSIST(a->x < b->x);
    STD_INSIST(c->x < d->x);
    STD_INSIST(a->x == c->x);
    STD_INSIST(b->x == d->x);
    STD_INSIST(a->y < c->y);
    STD_INSIST(left->x < a->x);
    STD_INSIST(right->x > b->x);
    STD_INSIST(left->style.size > 16.0f);
  }

  STD_TEST(AlignedRowsShareTheAmpersandColumn) {
    const chattex::Result aligned = chattex::layout(
        StringView(u8"\\begin{aligned} x &= y + z \\\\ aa &= b \\end{aligned}"),
        16.0f, true);

    STD_INSIST(aligned.ok);

    const chattex::Prim *eq0 = nullptr;
    const chattex::Prim *eq1 = nullptr;

    for (size_t i = 0; i < aligned.prims.length(); ++i) {
      const chattex::Prim &prim = aligned.prims[i];

      if (prim.kind == chattex::Prim::Kind::Text &&
          prim.text == StringView(u8"=")) {
        if (eq0 == nullptr) {
          eq0 = &prim;
        } else {
          eq1 = &prim;
        }
      }
    }

    STD_INSIST(eq0 != nullptr);
    STD_INSIST(eq1 != nullptr);
    STD_INSIST(eq0->x == eq1->x);

    const chattex::Prim *aa = findPrim(aligned, StringView(u8"aa"));
    const chattex::Prim *x = findPrim(aligned, StringView(u8"x"));

    STD_INSIST(aa != nullptr);
    STD_INSIST(x != nullptr);
    // The left column is right-aligned: the shorter "x" starts further right.
    STD_INSIST(aa->x < x->x);
  }

  STD_TEST(LeftRightDelimitersScaleToTheBody) {
    const chattex::Result delimited = chattex::layout(
        StringView(u8"\\left( \\frac{a}{b} \\right)"), 16.0f, true);

    STD_INSIST(delimited.ok);

    const chattex::Prim *left = findPrim(delimited, StringView(u8"("));
    const chattex::Prim *right = findPrim(delimited, StringView(u8")"));

    STD_INSIST(left != nullptr);
    STD_INSIST(right != nullptr);
    STD_INSIST(left->style.size > 16.0f);
    STD_INSIST(left->x < right->x);
  }

  STD_TEST(TextCommandStaysUprightBetweenTerms) {
    const chattex::Result result =
        chattex::layout(StringView(u8"a\\text{ and }b"), 16.0f, false);

    STD_INSIST(result.ok);

    const chattex::Prim *a = findPrim(result, StringView(u8"a"));
    const chattex::Prim *text = findPrim(result, StringView(u8" and "));
    const chattex::Prim *b = findPrim(result, StringView(u8"b"));

    STD_INSIST(a != nullptr);
    STD_INSIST(text != nullptr);
    STD_INSIST(b != nullptr);
    STD_INSIST(text->style.italic == false);
    STD_INSIST(a->style.italic == true);
    STD_INSIST(a->x < text->x);
    STD_INSIST(text->x < b->x);
  }
}
