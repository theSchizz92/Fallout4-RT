// What jumps in the heights of the cut, counted frame by frame while he walks (test word "classic cutjumps N"; part of inside.inl, tested by cutjumps_test.cpp). No includes: this file stands inside a namespace there.
//
// Every fine cell (32 units) is compared with itself one frame earlier. The program lets heights go at 5000 units a second at most, so more than kStill + kFast a second in one frame is a jump; a height that goes one way by
// more than kTurn and back by as much within kSoon seconds has flickered. Heights are held between a lowest and a highest one first: over and under those there is nothing a change could show.
struct CutJumps
{
    enum { kSide = 128, kWorst = 8 }; static constexpr float kStill = 40, kFast = 5500, kTurn = 40, kSoon = 2;
    struct Cell { int x = -2147483647, y = 0; float h = 0, end = 0; double moved = -1e9; signed char way = 0; bool changed = false; };   // end: the farthest it went the way it is going; moved: when it last went that way
    struct Jump { int x, y; float from, to, z; double at; bool shown; };
    Cell cell[kSide * kSide]; Jump worst[kWorst], back[kWorst]; int worstN = 0, backN = 0, series = 0, frames = 0, changed = 0, jumps = 0, jumpFrames = 0, jumpsShown = 0, backs = 0, backsShown = 0; float low = 1e9f, high = -1e9f; double time = 0, longest = 0; bool on = false, any = false; int turns = 0, planeWay = 0; float planeEnd = 0; double planeMoved = 0; bool planeIs = false;   // turns: how often the height from which everything goes in his room turned round within kSoon
    void Start(int n) { for (Cell& c : cell) c = Cell(); worstN = backN = frames = changed = jumps = jumpFrames = jumpsShown = backs = backsShown = 0; low = 1e9f; high = -1e9f; time = longest = 0; turns = planeWay = 0; planeIs = false; series = n; on = true; }   // (no whole copy of this: 650 KB would not fit on the stack)
    void Frame(float dt, float z) { ++frames; time += dt; longest = dt > longest ? dt : longest; low = z < low ? z : low; high = z > high ? z : high; any = false; }
    // The height from which everything goes in his room, once a frame: 8 or more one way, and 8 or more back within kSoon after it last went that way
    void Plane(float h)
    {
        const float e = h - planeEnd; if (!planeIs) { planeIs = true; planeEnd = h; return; } if (!planeWay) { if (e >= 8 || e <= -8) { planeWay = e > 0 ? 1 : -1; planeEnd = h; planeMoved = time; } return; }
        if (e * planeWay > 0) { planeEnd = h; planeMoved = time; } else if (e * planeWay <= -8) { turns += time - planeMoved < kSoon; planeWay = -planeWay; planeEnd = h; planeMoved = time; }
    }
    // One cell of this frame. shown(from, to): whether anything stands there between the two heights, asked only where the answer counts
    template <class F> void Put(int x, int y, float h, float least, float most, float dt, float z, F&& shown)
    {
        h = h < least ? least : h > most ? most : h; Cell& c = cell[(y & (kSide - 1)) * kSide + (x & (kSide - 1))]; if (c.x != x || c.y != y) { c = Cell(); c.x = x; c.y = y; c.h = c.end = h; return; }
        const float was = c.h, d = h - was, size = d < 0 ? -d : d; c.h = h; if (size > 4 && !c.changed) { c.changed = true; ++changed; }
        if (size > kStill + kFast * dt) { const bool s = shown(was, h); ++jumps; jumpsShown += s; if (!any) { any = true; ++jumpFrames; } Keep(worst, worstN, { x, y, was, h, z, time, s }); }
        if (c.way == 0) { if (size > 0) { const float e = h - c.end; if (e > kTurn || e < -kTurn) { c.way = e > 0 ? 1 : -1; c.end = h; c.moved = time; } } return; }
        const float on_ = (h - c.end) * c.way; if (on_ > 0) { c.end = h; c.moved = time; } else if (on_ < -kTurn) { if (time - c.moved < kSoon) { ++backs; const bool s = shown(c.end, h); backsShown += s; Keep(back, backN, { x, y, c.end, h, z, time, s }); } c.way = -c.way; c.end = h; c.moved = time; }
    }
    static void Keep(Jump* list, int& n, const Jump& j) { if (n < kWorst) { list[n++] = j; return; } int k = 0; for (int i = 1; i < kWorst; ++i) if (Less(list[i], list[k])) k = i; if (Less(list[k], j)) list[k] = j; }
    static bool Less(const Jump& a, const Jump& b) { if (a.shown != b.shown) return b.shown; const float p = a.to > a.from ? a.to - a.from : a.from - a.to, q = b.to > b.from ? b.to - b.from : b.from - b.to; return p < q; }
};
