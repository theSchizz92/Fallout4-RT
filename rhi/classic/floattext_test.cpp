// cl /EHsc /std:c++17 floattext_test.cpp: the rules of floattext_rules.h
#include "floattext_rules.h"
#include <cstdio>
using namespace floatrules;
static int bad = 0; static void Check(bool ok, const char* what) { if (!ok) { ++bad; printf("WRONG: %s\n", what); } }
int main()
{
    Text a = Read("Zo\xc3\xab \xe2\x80\x94 \xd0\x96"); Check(a.size() == 7 && a[2] == 0xeb && a[4] == 0x2014 && a[6] == 0x416, "UTF-8");
    Text b = Read("caf\xe9 \x93yes\x94"); Check(b.size() == 10 && b[3] == 0xe9 && b[5] == 0x201c, "Windows-1252"); Check(Read("ab\xe9").size() == 3, "1252 at the end of the string"); Check(Read(nullptr).empty() && Blank(Read(" \n ")), "blank");
    auto one = [](unsigned) { return 1.f; }; Text t = Read("the quick brown fox jumps over the lazy dog"); auto r = Break(t, 10, one); Check(r.size() == 5, "five lines of ten"); for (auto& q : r) { Check(q.width <= 10 && q.width == q.to - q.from && !Space(t[q.from]) && !Space(t[q.to - 1]), "a line"); }
    auto w = Wrap(t, 30, 60, one); Check(w.size() == 2, "two lines"); Check(std::fabs(w[0].width - w[1].width) < 6, "about equally long"); Check(Break(Read("aaaaaaaaaaaaaaaaaaaaaaaaa"), 10, one).size() == 3, "a long word is cut"); Check(Break(Read("a\nb"), 10, one).size() == 2, "a line feed");
    Text j; for (int i = 0; i < 25; ++i) j.push_back(0x3042); j[10] = 0x3002; r = Break(j, 10, one); Check(r.size() == 3 && r[0].to == 9 && j[r[1].from] != 0x3002, "Japanese: no full stop at the start of a line");
    std::string l; for (int i = 0; i < 60; ++i) l += "word "; Check(Wrap(Read(l.c_str()), 30, 60, one).size() <= 6, "a long text gets wider"); Check(std::fabs(Seconds(2) - 6.3f) < 1e-4f, "two lines stay 6.3 s");
    std::vector<Box> q = { { 0, 100, 50, 20 }, { 10, 95, 50, 20 }, { 20, 90, 50, 20 }, { 500, 90, 50, 20 } }; Apart(q, 4, 0, 1000); for (size_t i = 0; i < q.size(); ++i) for (size_t k = 0; k < i; ++k) Check(!Meet(q[i], q[k], 3.9f), "apart"); Check(q[0].y == 100 && q[3].y == 90, "who is free stays");
    q = { { 0, 10, 50, 20 }, { 0, 10, 50, 20 }, { 0, 10, 50, 20 } }; Apart(q, 4, 5, 1000); for (size_t i = 0; i < 3; ++i) { Check(q[i].y >= 5, "on the screen"); for (size_t k = 0; k < i; ++k) Check(!Meet(q[i], q[k], 3.9f), "apart at the top edge"); }
    printf(bad ? "%d wrong\n" : "floattext rules: all as they should be\n", bad); return bad;
}
