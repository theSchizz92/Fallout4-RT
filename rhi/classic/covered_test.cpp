// cl /EHsc /O2 covered_test.cpp : the map of covered places, without the game
#include "covered.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
static int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { ++bad; printf("FAILED line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
int main()
{
    using namespace covered; static unsigned char roof[N * N]; Places p; p.corner[0] = -2048; p.corner[1] = 4096; const auto has = [&](int x, int y) { return x >= 0 && y >= 0 && x < N && y < N && roof[y * N + x]; };
    Make(has, p); CHECK(!p.any, "nothing covered"); CHECK(!Is(p, 0, 6000), "nowhere");
    for (int turn = 0; turn < 50; ++turn) { srand(turn); memset(roof, 0, sizeof roof); for (int k = 0; k <= turn % 7; ++k) { const int x0 = rand() % N, y0 = rand() % N, w = 1 + rand() % 20, h = 1 + rand() % 20; for (int y = y0; y < y0 + h && y < N; ++y) for (int x = x0; x < x0 + w && x < N; ++x) roof[y * N + x] = 1; }
        Make(has, p); CHECK(p.any, "covered"); int wrong = 0; for (int y = -2; y < N + 2; ++y) for (int x = -2; x < N + 2; ++x) { bool want = false; for (int b = -1; b <= 1; ++b) for (int a = -1; a <= 1; ++a) want = want || has(x + a, y + b); want = want && x >= 0 && y >= 0 && x < N && y < N; for (float f : { 0.01f, 0.5f, 0.99f }) wrong += Is(p, p.corner[0] + (x + f) * 64, p.corner[1] + (y + f) * 64) != want; } CHECK(!wrong, "turn %d: %d places wrong", turn, wrong); }
    printf(bad ? "%d FAILED\n" : "all right\n", bad); return bad != 0;
}
