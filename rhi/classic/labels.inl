// Small words over a place in the world (names of things). Part of floattext.inl, inside its namespace; main thread.
//   Label(key, text, rgb, second, rgb2, at, weight): asked for again every frame it is to be seen; second: a line under it, may be null. Lower weight: keeps its place when names would overlap.
struct Name { UINT key; std::string text; unsigned rgb; int id; std::shared_ptr<Laid> laid; }; struct Tag { Name part[2]; float at[3], weight; UINT frame; bool see; floatrules::Box box; };
static std::vector<Tag> tags; static UINT tagFrame = 1;
static void Label(UINT key, const char* text, unsigned rgb, const char* second, unsigned rgb2, const float at[3], float weight)
{
    Tag* t = nullptr; for (Tag& o : tags) if (o.part[0].key == key) { t = &o; break; } if (!t) { tags.emplace_back(); t = &tags.back(); t->part[0].key = t->part[1].key = key; t->part[0].id = t->part[1].id = 0; }
    const char* const s[2] = { text ? text : "", second ? second : "" }; const unsigned c[2] = { rgb, rgb2 }; for (int i = 0; i < 2; ++i) { Name& n = t->part[i]; n.rgb = c[i]; if (n.text != s[i]) { n.text = s[i]; n.laid.reset(); n.id = 0; if (!n.text.empty()) Ask(n.id = nextId++, 1, n.text); } } memcpy(t->at, at, 12); t->weight = weight; t->frame = tagFrame;
}
static void TagLaid(int id, const std::shared_ptr<Laid>& laid) { for (Tag& t : tags) for (Name& n : t.part) if (n.id == id) n.laid = laid; }
static void PlaceTags(unsigned gen)   // once a frame: where they stand, none over another
{
    if (tags.empty()) { ++tagFrame; return; } const double t0 = NowMs(); static std::vector<Tag*> order; order.clear(); static std::vector<floatrules::Box> b; b.clear(); view::Pose p; const bool pose = classic::ReadPose(p);
    for (Tag& t : tags) {
        t.see = false; if (t.frame != tagFrame || !pose) continue; for (Name& n : t.part) if (n.laid && n.laid->gen != gen) { n.laid.reset(); Ask(n.id = nextId++, 1, n.text); } if (!t.part[0].laid || t.part[0].laid->quads.empty()) continue;
        float x, y, depth; view::Seen(p, { t.at[0], t.at[1], t.at[2] }, x, y, &depth); if (depth <= 1 || x < 0 || x > 1 || y < 0 || y > 1) continue; const Laid &a = *t.part[0].laid, *c = t.part[1].laid.get(); const float w = c ? std::max(a.w, c->w) : a.w, h = a.h + (c ? c->h * 0.86f : 0);
        t.box = { std::min(std::max(x * outW - w / 2, 4.f), outW - w - 4), y * outH - h, w, h }; t.see = true; order.push_back(&t);
    }
    std::sort(order.begin(), order.end(), [](const Tag* a, const Tag* c) { return a->weight < c->weight; }); for (Tag* t : order) b.push_back(t->box); floatrules::Apart(b, outH * 0.0012f, outH * 0.01f, outH * 0.99f); for (size_t i = 0; i < order.size(); ++i) order[i]->box.y = b[i].y;
    const UINT now = tagFrame++; if (tags.size() > 200) tags.erase(std::remove_if(tags.begin(), tags.end(), [&](const Tag& t) { return now - t.frame > 600; }), tags.end());
    static double sum = 0, worst = 0; static UINT n = 0; if (order.empty()) return; const double ms = NowMs() - t0; sum += ms; worst = std::max(worst, ms); if (++n % 600 == 300) Log("labels: %zu names; %.4f ms a frame to place them (worst %.2f)", order.size(), sum / n, worst);
}
template <class F, class U> static void DrawTags(F put, U usable)
{
    for (const Tag& t : tags) if (t.see) { float y = t.box.y; for (const Name& n : t.part) if (usable(n.laid)) { put(*n.laid, t.box.x + (t.box.w - n.laid->w) / 2, y, n.rgb); y += n.laid->h * 0.86f; } }
}
