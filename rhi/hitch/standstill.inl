// A report when the game stands still: no picture for 10 seconds after the first ones were shown. The log of a game that hangs and is closed by the player ends without a word otherwise
// (GitHub issue 47). Written: how long, whether the window is in front (the game stops by itself behind another window), how far the card is, and where the threads stand, as module + offset.
// At most three reports a run. One thread that wakes once a second; nothing on the game's threads. F4RHI_STANDSTILL=0: off.
namespace standstill {
static void Where(uintptr_t a, char* out, size_t room)
{
    HMODULE m = nullptr; char name[MAX_PATH] = "";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) && m) { GetModuleFileNameA(m, name, sizeof name); const char* s = strrchr(name, '\\'); snprintf(out, room, " %s+0x%llx", m == GetModuleHandleA(nullptr) ? "exe" : s ? s + 1 : name, (unsigned long long)(a - (uintptr_t)m)); }
    else snprintf(out, room, " %p", (void*)a);
}
static bool Ours(uintptr_t a)   // in the game or in this DLL
{
    HMODULE m = nullptr, self = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&Ours, &self);
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) && m && (m == self || m == GetModuleHandleA(nullptr));
}
static void One(DWORD id, const char* who)
{
    const HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id); if (!t) return;
    uintptr_t f[40]; int n = 0; const bool got = prof::Sample(f, n, t); CloseHandle(t); if (!got) return;
    char line[900]; size_t at = 0; line[0] = 0; for (int i = 0; i < n && i < 24 && at < sizeof line - 80; ++i) { Where(f[i], line + at, sizeof line - at); at += strlen(line + at); }
    Log("  %s %lu:%s", who, id, line);
}
static void Others(DWORD main)   // the threads that are at work in this DLL: one of them may hold what the main thread waits for
{
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = { sizeof e }; int said = 0; const DWORD me = GetCurrentThreadId(), process = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &e); ok && said < 24; ok = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != process || e.th32ThreadID == me || e.th32ThreadID == main) continue;
        const HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID); if (!t) continue;
        uintptr_t f[40]; int n = 0; const bool got = prof::Sample(f, n, t); CloseHandle(t); if (!got) continue;
        bool ours = false; for (int i = 0; i < n && !ours; ++i) ours = Ours(f[i]); if (!ours) continue;
        char line[500]; size_t at = 0; line[0] = 0; for (int i = 0; i < n && i < 12 && at < sizeof line - 80; ++i) { Where(f[i], line + at, sizeof line - at); at += strlen(line + at); }
        Log("  thread %lu:%s", e.th32ThreadID, line); ++said;
    }
    CloseHandle(snap);
}
static DWORD WINAPI Watch(void*)
{
    UINT64 seen = 0, told = 0; int still = 0, reports = 0;
    for (;;) {
        Sleep(1000); const UINT64 now = g_presentIndex; if (now != seen) { if (told) { Log("the game goes on: a new picture after %d s", still); told = 0; } seen = now; still = 0; continue; }
        if (now < 60) continue; ++still; if (still != 10 && still != 20) continue; if (still == 20 && !told) continue; if (still == 10 && ++reports > 3) return 0; told = 1;
        const DWORD main = g_gameWindow ? GetWindowThreadProcessId(g_gameWindow, nullptr) : 0; const HWND front = GetForegroundWindow(); DWORD owner = 0; if (front) GetWindowThreadProcessId(front, &owner);
        Log("no new picture for %d s (after picture %llu): the game stands still; its window is %s; the card has done %llu of %llu lists of this DLL's own, device 0x%08lx", still, (unsigned long long)now, owner == GetCurrentProcessId() ? "in front" : g_gameWindow && IsIconic(g_gameWindow) ? "minimised (the game may pause there by itself)" : "behind another (the game may pause there by itself)",
            g.fence12 ? (unsigned long long)g.fence12->GetCompletedValue() : 0, (unsigned long long)g.fenceValue, g.device12 ? (unsigned long)g.device12->GetDeviceRemovedReason() : 0);
        if (main) One(main, "main thread"); if (still == 10) Others(main);
    }
}
static void Start()
{
    static bool asked = false; if (asked) return; asked = true; if (EnvIs("F4RHI_STANDSTILL", "0")) return;
    if (HANDLE t = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(t);
}
}   // namespace standstill
