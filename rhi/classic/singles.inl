// The real triangles of single references: what the game has not merged, trees, buses, doors, whole houses among them. Part of cutobj.inl (namespace cutobj).
// Until they are known a thing counts as the box of its base form, full. The shapes that hang under a reference's root are copied out of the game's memory here, on the game's thread, a few a frame
// and never more than kSingleMs of it; the form is made of them on the thread of the models (ModelWork), once for all copies of a model that stand alike (singles.h, Name), and kept.
// Glass, beams of light and what is hidden are left out: they hide nothing. Pictures with holes (leaves) are marked. A reference whose shapes cannot be read keeps its box, and the log says which model and why.
struct Ask { Ref* ref; const char* geo; double next; int tries; std::vector<float> last; };   // geo: any shape of it that lives; last: how its shapes stood when they were looked at before
static std::vector<Ask> asking; static const double kSingleMs = 0.25; static long singlesMade = 0, singlesAgain = 0; static double singlesMs = 0, singlesWorst = 0;
static std::unordered_map<std::string, int> singlesNone;   // why, and how many
static std::vector<GeomRead> lacking; static std::unordered_map<const void*, std::shared_ptr<Readback>> brought;   // shapes without a copy in main memory: read back from the card by the renderer's own way
template <class T> static T Virtual(void* o, size_t at) { return *reinterpret_cast<T*>(*static_cast<char**>(o) + at); }

static void AskFor(Ref& r, const char* geo, double wait)   // under Hold
{
    if (!r.number || obj[r.number].flags & kCutNever) return; for (const Ask& a : asking) if (a.ref == &r) return; asking.push_back({ &r, geo, NowMs() + wait, 0, {} }); if (!r.how) unread[r.number] = 1;
}
static void AskNot(const Ref* r) { for (size_t i = 0; i < asking.size(); ++i) if (asking[i].ref == r) { if (i + 1 < asking.size()) asking[i] = std::move(asking.back()); asking.pop_back(); return; } }   // under Hold: it goes
static bool Knows(const Ref& r, const void* geo) { for (const Seen& s : r.seen) if (s.geo == geo) return true; return false; }

static void Shapes(char* n, const char* ref, std::vector<char*>& to, int depth, bool drawn)   // drawn: only what the game has drawn: below a node that shows one of several
{
    if (!n || depth > 40 || to.size() > 256) return; const UINT64 f = At<UINT64>(n, 0x108); if (depth && (f & 1 || (f >> 14 & 1 && At<const char*>(n, 0x110) && At<const char*>(n, 0x110) != ref))) return;   // hidden; or somebody else's
    if (Virtual<void* (*)(void*)>(n, 0x18)(n)) { drawn = drawn || Virtual<void* (*)(void*)>(n, 0x28)(n); char** kids = At<char**>(n, 0x128); const int c = At<unsigned short>(n, 0x132); for (int i = 0; kids && i < c; ++i) Shapes(kids[i], ref, to, depth + 1, drawn); return; }   // (+0x18: a node; +0x28: one that shows one of several; +0x40: a shape)
    if (Virtual<void* (*)(void*)>(n, 0x40)(n) && (!drawn || slotOf.count(n))) to.push_back(n);
}
static bool ShapesOf(const char* root, const char* ref, std::vector<char*>& to) { __try { Shapes(const_cast<char*>(root), ref, to, 0, false); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool World16(const char* node, float* x) { __try { memcpy(x, node + 0x70, 64); return XfSane(x); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool Glows(const char* geo) { __try { const char* const p = *reinterpret_cast<const char* const*>(geo + 0x138); return !p || *reinterpret_cast<const char* const*>(p) == g_effectPropertyVtable; } __except (EXCEPTION_EXECUTE_HANDLER) { return true; } }   // no material, or one of the effects: it hides nothing
static bool CopyRaw(const GeomRead& r, UINT stride, UINT take, unsigned char* v, unsigned short* t) { __try { for (UINT i = 0; i < r.vertices; ++i) memcpy(v + (size_t)i * take, r.vdata + (size_t)i * stride, take); memcpy(t, r.idata, (size_t)r.triangles * 6); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static void Own(const Ref& r, const float* x, CutObj& b)   // its box from its own triangles, as its root stands
{
    for (int k = 0; k < 3; ++k) { b.mid[k] = (x[k] * r.mid[0] + x[4 + k] * r.mid[1] + x[8 + k] * r.mid[2]) * x[15] + x[12 + k]; for (int a = 0; a < 3; ++a) b.axis[a][k] = x[a * 4 + k]; b.half[k] = r.half[k] * fabsf(x[15]); }
}
static bool BoxOf(const Ref& r, const char* ref, const char* root, CutObj& b, CutObjInfo& i) { if (!RefBox(ref, root, b, i)) return false; float x[16]; if (r.form && World16(root, x)) Own(r, x, b); return true; }
static const char* const kLater = "later";
static const char* ReadSingle(Ask& a)   // one reference: null when its shapes are copied, kLater, or why they cannot be
{
    Ref& r = *a.ref; { const auto s = slotOf.find(a.geo); if (s == slotOf.end() || slots[s->second].ref != &r) { a.geo = nullptr; for (const Seen& e : r.seen) if (const auto q = slotOf.find(e.geo); q != slotOf.end() && slots[q->second].ref == &r) a.geo = static_cast<const char*>(e.geo); if (!a.geo) return "none of its shapes is there any more"; } }
    char* ref = nullptr; const char* root = nullptr; if (!RefRead(a.geo, &ref, &root) || ref != r.key) return "its root is not found"; float x[16]; if (!World16(root, x)) return "its root stands nowhere"; static std::vector<char*> g_; g_.clear(); if (!ShapesOf(root, ref, g_)) return "its shapes cannot be read"; if (g_.size() > 256) return "more than 256 shapes";
    std::vector<Seen> seen; std::vector<GeomRead> read; std::vector<float> now; const char* why = nullptr; int glass = 0; size_t tris = 0;
    for (char* geo : g_) {
        Seen s = { geo, {} }; float w[16]; if (!World16(geo, w) || !singles::Relative(w, x, s.at)) { why = "a shape stands nowhere"; continue; } GeomRead e; if (!ReadGeometry(geo, &e)) { why = "a shape cannot be read"; continue; }
        const bool holes = e.alpha && e.alphaFlags & 0x200; if (!e.triangles || !e.vertices || !e.shape || (e.alpha && e.alphaFlags & 1 && !holes) || Glows(geo)) { ++glass; seen.push_back(s); continue; }
        if (e.skinned) { why = "it hangs on bones"; continue; } if (e.type == 4) { why = "its shape changes"; continue; } const UINT stride = (UINT)(e.desc & 0xf) * 4; if (stride < ((e.desc >> 54) & 1 ? 12u : 8u) || !((e.desc >> 44) & 1) || e.triangles > 400000) { why = "its layout is not known"; continue; } if (e.type == 5 && e.lod0 && e.lod0 <= e.triangles) e.triangles = e.lod0;
        if (!e.vdata || !e.idata) { const auto b = brought.find(e.shape); if (b == brought.end()) { lacking.push_back(e); if (!why) why = kLater; continue; } if (b->second->vertices.size() < (size_t)stride * e.vertices || b->second->indices.size() < (size_t)e.triangles * 6) { why = "what was read back is too short"; continue; } e.vdata = b->second->vertices.data(); e.idata = b->second->indices.data(); }
        s.solid = true; seen.push_back(s); read.push_back(e); tris += e.triangles; now.insert(now.end(), s.at, s.at + 12); }
    if (why == kLater) { if (++a.tries > 40) return "no copy of it in main memory, and none came back from the card"; a.next = NowMs() + 200; return kLater; } if (why) return why; if (read.empty()) return glass ? "it is glass or light alone" : "it has no shapes"; if (tris > 600000) return "more than 600,000 triangles";
    if (r.how >= 2) {   // read before: a part of it moves (a door), or there is one more. Again only when it has come to rest
        bool still = now.size() == a.last.size(); for (size_t i = 0; still && i < now.size(); i += 12) still = !singles::Moved(&now[i], &a.last[i]); if (!still) { a.last = std::move(now); if (++a.tries > 40) return "a part of it never rests"; a.next = NowMs() + 250; return kLater; } ++singlesAgain; }
    std::vector<singles::Raw> raw(read.size()); size_t k = 0; for (const Seen& s : seen) { if (!s.solid) continue; const GeomRead& e = read[k]; singles::Raw& q = raw[k++]; const UINT stride = (UINT)(e.desc & 0xf) * 4; q.full = (e.desc >> 54) & 1; q.n = e.vertices; q.leaf = e.alpha && e.alphaFlags & 0x200; memcpy(q.at, s.at, sizeof q.at); const UINT take = q.full ? 12 : 8;
        q.v.resize((size_t)q.n * take); q.t.resize((size_t)e.triangles * 3); if (!CopyRaw(e, stride, take, q.v.data(), q.t.data())) return "its vertices cannot be read"; if (take == 8) for (UINT i = 0; i < q.n; ++i) q.v[(size_t)i * 8 + 6] = q.v[(size_t)i * 8 + 7] = 0; }   // (the fourth half is no place)
    const UINT64 name = singles::Name(raw); r.seen = std::move(seen); std::lock_guard<std::mutex> l(modelLock); auto& e = models[name]; if (!e) { e = std::make_unique<Model>(); e->raw = std::move(raw); modelTodo.push_back(e.get()); ModelThread(); } r.model = e.get(); r.how = 2; return nullptr;
}
static void Settle(Ref& r, const char* why)   // under Hold: its triangles are there, or it keeps its box
{
    const unsigned short n = r.number; unread[n] = 0; const char* geo = nullptr; for (const Seen& s : r.seen) if (slotOf.count(s.geo)) geo = static_cast<const char*>(s.geo); char* ref = nullptr; const char* root = nullptr; const bool there = geo && RefRead(geo, &ref, &root) && ref == r.key;
    if (!why && !there) { r.how = 0; return; } r.how = why ? 4 : 3; const CutForm* const was = r.form; r.form = why ? nullptr : r.model->form; if (!why) { memcpy(r.mid, r.model->mid, 12); memcpy(r.half, r.model->half, 12); ++singlesMade; }
    if (why) { ++singlesNone[why]; static std::unordered_map<std::string, int> said; if (said.size() < 80 && !said[std::string(info[n].model) + why]++) Log("cut objects: a single thing goes by its box: %s (ref %x, type %02x): %s", info[n].model[0] ? info[n].model : "no model", r.form_, info[n].baseType, why); if (!was) return; }
    CutObj b = {}; CutObjInfo i; if (!there || !BoxOf(r, ref, root, b, i)) return; CutObj& o = obj[n]; memcpy(o.mid, b.mid, sizeof b.mid + sizeof b.axis + sizeof b.half); shapeAt[n] = CutShape::Of(r.form); if (r.tile) { memcpy(r.told, o.mid, 12); Touch(*r.tile); }
}
static void Singles()   // main thread, under Hold, while objects are asked for
{
    const double from = NowMs(); static size_t turn = 0; for (size_t k = asking.size(); k-- > 0 && !asking.empty() && NowMs() - from < kSingleMs;) {
        if (++turn >= asking.size()) turn = 0; Ask& a = asking[turn]; if (a.next > from) continue; Ref& r = *a.ref; const char* why = nullptr; if (r.how == 2 && r.model && !r.model->state) continue;
        if (r.how == 2 && r.model) { Settle(r, r.model->state == 2 ? "no triangle of it can be used" : nullptr); r.model = nullptr; } else { why = ReadSingle(a); if (!why || why == kLater) continue; Settle(r, why); } AskNot(&r); }
    const double ms = NowMs() - from; singlesMs += ms; singlesWorst = (std::max)(singlesWorst, ms);
}
static void Bring()   // main thread, without the list's lock: asks the renderer for shapes that have no copy in main memory
{
    for (GeomRead& e : lacking) { std::shared_ptr<Readback> keep; if (EnsureCpuData(e, keep) && keep) brought[e.shape] = keep; } lacking.clear(); if (asking.empty()) brought.clear();
}
static bool Unread(const Tile& t) { for (unsigned short n : t.number) if (unread[n]) return true; return false; }
static void SinglesTell()   // under Look
{
    int single = 0, form = 0, wait = 0; for (const auto& e : refs) { if (!e.second->number || obj[e.second->number].flags & kCutNever) continue; ++single; form += e.second->form != nullptr; wait += unread[e.second->number]; } std::string why; for (const auto& e : singlesNone) { char w[160]; sprintf_s(w, "; %d: %s", e.second, e.first.c_str()); why += w; }
    Log("cut objects: single references: %d, with their triangles %d, not read yet %d; %ld settled, %ld read again after a part moved; %.1f ms of the game's thread in all, %.2f in the worst frame%s", single, form, wait, singlesMade, singlesAgain, singlesMs, singlesWorst, why.c_str());
}
