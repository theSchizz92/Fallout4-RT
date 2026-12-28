// Tests of singles.h: the shapes of one reference put together, against the same places worked out in the world.
#define NOMINMAX
#include "singles.h"
#include <cstdio>
#include <random>
using namespace singles;
static int failed = 0; static void Check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); failed += !ok; }
static unsigned short ToHalf(float f) { if (f == 0) return 0; int e; const float m = std::frexp(std::fabs(f), &e); return (unsigned short)((f < 0 ? 0x8000 : 0) | (e + 14) << 10 | ((int)std::lround(m * 2048) & 1023)); }   // (for numbers that fit)
struct Turn { float x[16]; Turn(float a, float b, float px, float py, float pz, float s) { const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b), r[3][3] = { { ca, sa, 0 }, { -sa * cb, ca * cb, sb }, { sa * sb, -ca * sb, cb } }; for (int i = 0; i < 3; ++i) { for (int k = 0; k < 3; ++k) x[i * 4 + k] = r[i][k]; x[i * 4 + 3] = 0; } x[12] = px; x[13] = py; x[14] = pz; x[15] = s; }
    void To(const float* p, float* w) const { for (int k = 0; k < 3; ++k) w[k] = (x[k] * p[0] + x[4 + k] * p[1] + x[8 + k] * p[2]) * x[15] + x[12 + k]; } };
static Raw Boards(const float* p, int n, bool full, bool leaf) { Raw r; r.n = (unsigned)n; r.full = full; r.leaf = leaf; for (int i = 0; i < n; ++i) { if (full) { const auto* c = reinterpret_cast<const unsigned char*>(p + i * 3); r.v.insert(r.v.end(), c, c + 12); } else { const unsigned short h[4] = { ToHalf(p[i * 3]), ToHalf(p[i * 3 + 1]), ToHalf(p[i * 3 + 2]), 0 }; const auto* c = reinterpret_cast<const unsigned char*>(h); r.v.insert(r.v.end(), c, c + 8); } } for (int i = 0; i + 2 < n; ++i) { r.t.push_back((unsigned short)i); r.t.push_back((unsigned short)(i + 1)); r.t.push_back((unsigned short)(i + 2)); } return r; }
int main()
{
    Check(Half(0x3c00) == 1 && Half(0xc000) == -2 && Half(0x0001) > 0 && std::fabs(Half(ToHalf(123.25f)) - 123.25f) < 0.1f && std::fabs(Half(ToHalf(-0.3f)) + 0.3f) < 0.001f, "halves are read as they are meant");
    std::mt19937 g(5); std::uniform_real_distribution<float> u(-1, 1); std::vector<float> a, b; for (int i = 0; i < 60; ++i) { a.push_back(u(g) * (i % 3 == 2 ? 300 : 30)); b.push_back(u(g) * 100); }
    const Turn root(0.7f, 0.1f, 83000, -21000, 1500, 1.3f), low(0.7f, 0.1f, 83000, -21000, 1500, 1.3f), crown(-0.4f, 0.6f, 83010, -21005, 1900, 2.f); std::vector<Raw> s = { Boards(a.data(), 20, true, false), Boards(b.data(), 20, false, true) }; Check(Relative(low.x, root.x, s[0].at) && Relative(crown.x, root.x, s[1].at), "a shape's place in its reference");
    { bool one = true; for (int k = 0; k < 12; ++k) one = one && std::fabs(s[0].at[k] - (k % 5 == 0)) < 0.001f; Check(one, "... one that stands as the root does is at its place"); }
    float mid[3], half[3]; auto f = Make(s, mid, half); int bad = 0, soft = 0; float over = 0; for (int w = 0; w < 2; ++w) for (int i = 0; i < 20; ++i) { float p[3], q[3] = {}; (w ? crown : low).To((w ? b : a).data() + i * 3, p); for (int k = 0; k < 3; ++k) { for (int c = 0; c < 3; ++c) q[k] += (p[c] - root.x[12 + c]) * root.x[k * 4 + c]; q[k] = (q[k] / root.x[15] - mid[k]) / half[k]; over = (std::max)(over, std::fabs(q[k])); }
        float best = 1e9f; for (const auto& e : f->tri) for (const auto& v : e.p) { float d = 0; for (int k = 0; k < 3; ++k) d = (std::max)(d, std::fabs(v[k] / CutForm::kOne - q[k]) * half[k]); best = (std::min)(best, d); } bad += best > 0.3f; }
    for (int i = 0; i < (int)f->tri.size(); ++i) soft += f->Soft(i); Check(!bad && over > 0.99f && over < 1.01f, "all places are where the game draws them, and the box is just as large"); Check(f->tri.size() == 36 && soft == 18 && f->told, "the leaves are known from the wood");
    { const Turn root2(-1.9f, 0.1f, -4000, 9000, 20, 0.5f); std::vector<Raw> t = s; float rel[12]; (void)rel; const uint64_t n = Name(s); Turn low2 = root2; Check(Relative(low2.x, root2.x, t[0].at) && Name(t) == n, "another copy, turned and of another size, has the same name"); t[1].at[3] += 5; Check(Name(t) != n && Moved(t[1].at, s[1].at) && !Moved(s[1].at, s[1].at), "... one with a part moved has another"); t = s; t[1].leaf = false; Check(Name(t) != n, "... and one without leaves"); }
    { std::vector<Raw> t = s; t[1].t[4] = 20; Check(!Make(t, mid, half), "a corner that is none: nothing is made of it"); t = s; const float nan = std::nanf(""); memcpy(t[0].v.data(), &nan, 4); Check(!Make(t, mid, half), "... nor of a place that is none"); Check(!Make({}, mid, half), "... nor of nothing"); }
    puts(failed ? "NOT all right" : "all right"); return failed != 0;
}
