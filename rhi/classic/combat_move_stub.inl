// Stand-in for a build without hexmove.inl: an actor goes because its own brain is let loose for a moment (no round of it
// is let out), until it has gone as far as it was sent or its time is over. Where it goes is its own choice. Empty as soon as hexmove.inl lies beside it.
#if !__has_include("hexmove.inl")   // empty as soon as the real one is there
extern "C++" { namespace hexmove {
static struct { void* actor; float from[3], far_; double until, still; float last[3]; } going;
static std::atomic<float> ax{ -1 }, ay{ -1 };   // (the real one's arrow)
static float Way(const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1]; return sqrtf(x * x + y * y); }
static int Cost(const float from[3], const float to[3]) { return turns::Hexes(Way(from, to)); }
static bool ActorGoTo(void* actor, const float target[3], bool)
{
    fight::Unit* u = fight::Find(actor); if (!u) return false; const float* at = fight::Place(actor); going.actor = actor; memcpy(going.from, at, 12); memcpy(going.last, at, 12); going.far_ = Way(at, target); going.until = NowMs() + 1500 + going.far_ * 6; going.still = NowMs() + 1500; u->held = false; return true;
}
static void Stop(void* actor) { if (going.actor == actor) going.actor = nullptr; if (fight::Unit* u = fight::Find(actor)) u->held = true; }
static bool Moving(void* actor)
{
    if (going.actor != actor) return false; const float* at = fight::Place(actor); const double now = NowMs(); if (Way(at, going.last) > 12) { memcpy(going.last, at, 12); going.still = now + 900; }
    if (Way(at, going.from) >= going.far_ - 30 || now > going.until || now > going.still) { Stop(actor); return false; } return true;
}
} }
#endif
