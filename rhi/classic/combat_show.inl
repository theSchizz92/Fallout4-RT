// What the turn-based combat shows: every word and number of it goes through these few functions: to the bar (bar.inl), what the pointer means and the small words over people to floattext. Main thread.
extern "C++" {
namespace fight {
static void ShowFight(bool on, bool mine, int ap, int most, const char* whose, bool foe = true)   // every frame of a fight
{
    bar::Fight(on, mine, ap, most); if (!on || !bar::place.there || floattext::outW <= 0) { floattext::Mark(24, nullptr, 0, 0, 0, 0, 0, 0, false); return; }
    char t[96] = "Your turn"; mine = mine || !whose; if (!mine) { const size_t n = strlen(whose); sprintf_s(t, n && whose[n - 1] == 's' ? "%.60s' turn" : "%.60s's turn", whose); } const float x = bar::place.x1 * floattext::outW, y = (bar::place.y0 - 0.018f) * floattext::outH; floattext::Mark(24, t, mine ? 0x3cff4b : foe ? 0xff5252 : 0xffff5a, 0, x, y, x, y, true);   // over the bar's right end, where its lights for the end of the turn are: whose turn it is, also when nobody is in the picture
}
static void ShowWeapon(const char* mode, int cost) { bar::Weapon(mode, cost); }   // "SINGLE", "AIMED", "BURST", "AUTO", "MELEE"
static void ShowArmour(int ac) { bar::Armour(ac); }
static void ShowLine(const char* utf8) { Log("combat: message: %s", utf8); bar::Log(utf8); }   // a whole sentence for the message screen
static void ShowOver(void* actor, const char* utf8, unsigned rgb, float seconds) { floattext::Say(actor, utf8, rgb, seconds); }   // small words over somebody
}   // namespace fight
}
