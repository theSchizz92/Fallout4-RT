// Our rows on the Gameplay page of the game's settings. Part of f4rhi.cpp; needs visibility.inl (detour) and options/options_glue.inl.
//
// The page's movie hands an array to exe+0xbc1170, which fills in the values of the game's own rows; whatever else has an ID by then is shown too
// (docs/port/options_menu.md, section 5; the Display page gets its rows the same way, from the executable). A change comes back by its ID through the
// executable's F4RHI_OptionsMenuChange, whatever page it is on.
namespace gamemenu {
struct Value { void* owner = nullptr; UINT type = 0, pad = 0; union { double number; UINT64 whole; void* object; const char* text; }; void* movie = nullptr; Value() : whole(0) {} };   // Scaleform's: 4 a whole number, 5 a number, 6 a text of ours; 0x40: to be given back
static_assert(sizeof(Value) == 0x20 && offsetof(Value, object) == 0x10, "GFx::Value");
using FillFn = void (__fastcall*)(void* menu, const Value* rows); static FillFn fillWas = nullptr;
static void Release(Value& v) { if (v.type & 0x40) reinterpret_cast<void (*)(void*, Value*, void*)>(classic::Exe() + RVA(0x20b9c80))(v.owner, &v, v.object); v.type = 0; v.owner = nullptr; }
static void Set(const Value& row, const char* name, Value& v) { reinterpret_cast<bool (*)(void*, void*, const char*, Value*, bool)>(classic::Exe() + RVA(0x20d05e0))(row.owner, row.object, name, &v, (row.type & 0x8f) == 10); }
static void Number(const Value& row, const char* name, double n) { Value v; v.type = 5; v.number = n; Set(row, name, v); }
static void Whole(const Value& row, const char* name, UINT n) { Value v; v.type = 4; v.whole = n; Set(row, name, v); }
static void Text(const Value& row, const char* name, const char* t) { Value v; v.type = 6; v.text = t; Set(row, name, v); }
static void Push(const Value& list, const Value& v) { reinterpret_cast<bool (*)(void*, void*, const Value*)>(classic::Exe() + RVA(0x20c2970))(list.owner, list.object, &v); }
static void Append(void* menu, const Value* rows)
{
    __try {
        void* const movie = menu ? classic::At<void*>(menu, 0x40) : nullptr; if (!movie || !rows || !rows->owner) return;
        for (int i = 0; i < 64; ++i) {
            F4RhiMenuRow r; r.size = sizeof r; if (!IngameRow(i, &r, true)) break; Value row; reinterpret_cast<void (*)(void*, Value*, const char*, const Value*, UINT)>(classic::Exe() + RVA(0x20ff480))(movie, &row, nullptr, nullptr, 0); if (!row.owner) break;
            Text(row, "text", r.text); Whole(row, "movieType", (UINT)r.movieType); Whole(row, "ID", r.id); Number(row, "value", r.value); Number(row, "defaultVal", r.value);
            if (r.movieType == 1) { Value names; reinterpret_cast<void (*)(void*, Value*)>(classic::Exe() + RVA(0x20ff050))(movie, &names); if (names.owner) { for (int c = 0; c < r.choiceCount && c < 8; ++c) { Value n; n.type = 6; n.text = r.choices[c]; Push(names, n); } Set(row, "options", names); Release(names); } }
            Push(*rows, row); Release(row);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("options in the game's menu: the Gameplay page could not be added to"); }
}
static void __fastcall Fill(void* menu, const Value* rows) { fillWas(menu, rows); Append(menu, rows); }
static void Test()   // console word "pagetest", with the pause menu open: the page's own function is given ten empty rows, as its movie does; then how many there are, and ours switched off and on
{
    __try {
        char* const ui = static_cast<char*>(classic::Global(classic::kUi)); const UINT n = ui ? classic::At<UINT>(ui, 0x1a0) : 0; void** const list = n && n < 64 ? classic::At<void**>(ui, 0x190) : nullptr;   /* the menus that are up, the last on top */ if (!list || !fillWas) { Log("pagetest: %u menus open, the page is %s", n, fillWas ? "ours" : "not ours"); return; }
        for (UINT m = 0; m < n; ++m) { char* const menu = static_cast<char*>(list[m]); void* const movie = menu ? classic::At<void*>(menu, 0x40) : nullptr; Log("pagetest: menu %u of %u: function table exe+0x%zx, movie %p", m, n, menu ? (size_t)(classic::At<char*>(menu, 0) - classic::Exe()) : 0, movie); }
        void* menu = nullptr; for (UINT m = 0; m < n; ++m) if (list[m] && classic::At<void*>(list[m], 0x40)) menu = list[m]; if (!menu) return; void* const movie = classic::At<void*>(menu, 0x40); Value rows; reinterpret_cast<void (*)(void*, Value*)>(classic::Exe() + RVA(0x20ff050))(movie, &rows); if (!rows.owner) return;
        for (int i = 0; i < 10; ++i) { Value row; reinterpret_cast<void (*)(void*, Value*, const char*, const Value*, UINT)>(classic::Exe() + RVA(0x20ff480))(movie, &row, nullptr, nullptr, 0); Push(rows, row); Release(row); }
        reinterpret_cast<FillFn>(classic::Exe() + RVA(0xbc1170))(menu, &rows);
        for (UINT i = 9; i < 13; ++i) { Value v; reinterpret_cast<bool (*)(void*, void*, UINT, Value*)>(classic::Exe() + RVA(0x20a5b50))(rows.owner, rows.object, i, &v); Log("pagetest: row %u: type 0x%x%s", i, v.type, (v.type & 0x8f) == 8 ? " (there)" : ""); Release(v); } Release(rows);
        const int index = IngameOption(0, true); char v[f4opt::VALUE]; if (index < 0) return; for (double to : { 0.0, 1.0 }) { const int r = F4RHI_OptionsMenuChange(kIngameIdBase + (unsigned)index, to); f4opt::Get(index, v, sizeof v); Log("pagetest: %s to %.0f: answer %d, now %s", f4opt::T().o[index].name, to, r, v); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("pagetest: failed"); }
}
static void Frame()   // main thread; once
{
    static bool done = false; if (done) return; done = true; static const unsigned char first[] = { 0x48, 0x8b, 0xc4, 0x55, 0x48, 0x8d, 0x68, 0xa1 };
    if (IngameAsked()) Log("options in the game's menu: the Gameplay page: %s", detour::Entry("the settings' Gameplay page", 0xbc1170, first, sizeof first, reinterpret_cast<void*>(Fill), reinterpret_cast<void**>(&fillWas)) ? "ours" : "left alone");
}
}   // namespace gamemenu
