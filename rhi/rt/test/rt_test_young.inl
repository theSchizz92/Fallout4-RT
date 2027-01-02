// rt_test -young: the bounced light where the history is short (a cut, a turn of the camera), in rooms that little light finds: issue 37's bright dots and the black holes
// between them. Error as everywhere (sum of the differences over the reference's sum); grain: the same for what is left of a pixel once the 7 x 7 around it are taken off.
static double Grain(const Img& a, const Img& ref, const Img* hist = nullptr, float from = 0, float to = 1e9f)
{
    auto fine = [](const Img& m) { Img o = m; const int R = 3; for (int y = 0; y < m.h; ++y) for (int x = 0; x < m.w; ++x) { float s = 0; int n = 0; for (int j = -R; j <= R; ++j) for (int i = -R; i <= R; ++i) { const int u = x + i, v = y + j; if (u < 0 || v < 0 || u >= m.w || v >= m.h) continue; s += Lum(m.at(u, v)); ++n; } o.at(x, y)[0] = Lum(m.at(x, y)) - s / n; } return o; };
    const Img fa = fine(a), fr = fine(ref); double s = 0, r = 0;
    for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) { if (hist) { const float l = hist->at(x, y)[3]; if (!(l >= from && l < to)) continue; } s += std::fabs(fa.at(x, y)[0] - fr.at(x, y)[0]); r += Lum(ref.at(x, y)); }
    return r > 0 ? s / r : 0;
}
static double ErrorWhere(const Img& a, const Img& ref, const Img& hist, float from, float to, double* share)
{
    double s = 0, r = 0; long n = 0, all = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) { const float l = hist.at(x, y)[3], v = Lum(ref.at(x, y)); if (l <= 0) continue; ++all; if (!(l >= from && l < to)) continue; ++n; s += std::fabs(Lum(a.at(x, y)) - v); r += v; }
    if (share) *share = all ? (double)n / all : 0; return r > 0 ? s / r : 0;
}
static int YoungTests(const std::string& out)
{
    const rtp::Light lamp = PointLight(kLamp, 500, 5.0f, 4.2f, 3.0f), closet = PointLight(kClosetLamp, 400, 30, 30, 30); const V3 centre = { kIx, 0, 150 }; const Camera in = InteriorCamera();
    struct Room { const char* name; std::vector<rtp::Light> lights; UINT flags; } rooms[] = {
        { "a lamp behind a door ajar", { closet }, 0 }, { "daylight through a door", {}, rtp::FLAG_SUN | rtp::FLAG_BACKSUN }, { "a lit room", { lamp, closet }, 0 } };
    if (const char* e = getenv("GI_YOUNG")) passes.settings.giYoung = (UINT)atoi(e); if (const char* e = getenv("GI_YOUNG_GAIN")) passes.settings.giYoungGain = (UINT)atoi(e);
    if (const char* e = getenv("GI_ATROUS")) passes.settings.giAtrous = (UINT)atoi(e); if (const char* e = getenv("RT_GISPOTS")) passes.settings.giSpots = (float)atof(e);
    const UINT was = passes.settings.giYoung; const int at[7] = { 1, 2, 3, 5, 8, 16, 48 }; int nr = 0;
    for (const Room& room : rooms) {
        Opt o; o.scene = 1; o.flags = room.flags; o.lights = (UINT)room.lights.size(); if (!room.lights.empty()) SetLights(room.lights, centre); else SetLights({ lamp }, centre);
        const Img ref = RRef(in, o, RView(), 32, 64); printf("%s (mean light %.4f):\n", room.name, [&] { double s = 0; for (int y = 0; y < ref.h; ++y) for (int x = 0; x < ref.w; ++x) s += Lum(ref.at(x, y)); return s / (ref.w * ref.h); }());
        double e[2][7], g[2][7];
        for (int m = 0; m < 2; ++m) { passes.settings.giYoung = m ? was : 0; passes.ResetHistory(); frameIndex = 5000;
            for (int i = 1, k = 0; i <= 48; ++i) { RFrame(in, in, o, false); if (i != at[k]) continue; const Img got = RHalf(false); e[m][k] = RelError(got, ref); g[m][k] = Grain(got, ref); ++k;
                if (i <= 5) { char n[160]; snprintf(n, sizeof n, "young%d_%d_frame%d.png", nr, m, i); SavePng(out + n, got, 1, (float)(0.25 / (std::max)(1e-4, (double)Lum(ref.at(ref.w / 2, ref.h / 2))))); } } }
        for (int m = 0; m < 2; ++m) { printf("    still, %-14s error after 1, 2, 3, 5, 8, 16, 48 frames:", m ? "with giYoung" : "without"); for (double v : e[m]) printf(" %.4f", v); printf("   grain:"); for (double v : g[m]) printf(" %.4f", v); printf("\n"); }
        {   // settled: how bright, and how far off; the light goes out and comes back
            auto mean = [](const Img& a) { double s = 0; for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) s += Lum(a.at(x, y)); return s / (a.w * a.h); };
            passes.ResetHistory(); frameIndex = 5000; for (int i = 0; i < 200; ++i) RFrame(in, in, o, false);
            double b = 0, er = 0, gr = 0; Img got; for (int i = 0; i < 8; ++i) { for (int k = 0; k < 12; ++k) RFrame(in, in, o, false); got = RHalf(false); b += mean(got) / mean(ref) / 8; er += RelError(got, ref) / 8; gr += Grain(got, ref) / 8; }
            { char n[160]; snprintf(n, sizeof n, "young%d_settled.png", nr); SavePng(out + n, got, 1, (float)(0.25 / (std::max)(1e-4, (double)Lum(ref.at(ref.w / 2, ref.h / 2))))); snprintf(n, sizeof n, "young%d_ref.png", nr); SavePng(out + n, ref, 1, (float)(0.25 / (std::max)(1e-4, (double)Lum(ref.at(ref.w / 2, ref.h / 2))))); }
            printf("    settled: %.3f of the reference's light, error %.4f, grain %.4f\n", b, er, gr);
            Expect(b > 0.95 && b < 1.01 && er < 0.06, "%s: settled, neither brighter nor blotchy (%.3f of the reference's light, error %.4f; until 2.0.0 1.02 and 0.07 in the dark rooms)", room.name, b, er);
            Opt d = o; d.flags = 0; d.lights = 1; const rtp::Light none = PointLight(kLamp, 1, 0, 0, 0); printf("    out after 1, 2, 4, 8, 16, 32, 64 frames:"); SetLights({ none }, centre);
            for (int i = 1, k = 1; i <= 64; ++i) { RFrame(in, in, d, false); if (i == k) { printf(" %.3f", mean(RHalf(false)) / mean(ref)); k *= 2; } }
            for (int i = 0; i < 200; ++i) RFrame(in, in, d, false); if (!room.lights.empty()) SetLights(room.lights, centre); else SetLights({ lamp }, centre);
            double back = 0; printf("   on again:"); for (int i = 1, k = 1; i <= 64; ++i) { RFrame(in, in, o, false); if (i == k) { back = mean(RHalf(false)) / mean(ref); printf(" %.3f", back); k *= 2; } } printf("\n");
            Expect(back > 0.94, "%s: 64 frames after it has come on again the light is there (%.3f)", room.name, back); }
        // a turn: 1.2 degrees a frame, the picture after 24 frames, by how long a pixel has been seen
        double te[2][3], tg[2][3], share[3] = {}; Camera last = in; Img tref;
        for (int m = 0; m < 2; ++m) { passes.settings.giYoung = m ? was : 0; passes.ResetHistory(); frameIndex = 5000; Camera c0 = in, c1 = in; const V3 d = in.target - in.eye;
            for (int i = 0; i < 24; ++i) { const float a = i * 1.2f * 3.14159265f / 180; c1 = c0; c0.target = in.eye + V3{ d.x * std::cos(a) + d.y * std::sin(a), -d.x * std::sin(a) + d.y * std::cos(a), d.z }; c0.Update(); if (!i) c1 = c0; RFrame(c0, c1, o, false); }
            const Img got = RHalf(false), hist = Crop(ReadBack(passes.GiHistory()), got.w, got.h); if (!m) { last = c0; tref = RRef(c0, o, RView(), 32, 64); passes.settings.giYoung = 0; }
            const float band[4] = { 0.5f, 3.5f, 12.5f, 1e9f }; for (int b = 0; b < 3; ++b) { te[m][b] = ErrorWhere(got, tref, hist, band[b], band[b + 1], &share[b]); tg[m][b] = Grain(got, tref, &hist, band[b], band[b + 1]); }
            char n[160]; snprintf(n, sizeof n, "young%d_%d_turn.png", nr, m); SavePng(out + n, got, 1, (float)(0.25 / (std::max)(1e-4, (double)Lum(ref.at(ref.w / 2, ref.h / 2))))); }
        for (int m = 0; m < 2; ++m) printf("    turning, %-12s error where seen for 1 to 3, 4 to 12, more frames (%.1f, %.1f, %.1f %% of the picture): %.4f %.4f %.4f   grain: %.4f %.4f %.4f\n", m ? "with giYoung" : "without", 100 * share[0], 100 * share[1], 100 * share[2], te[m][0], te[m][1], te[m][2], tg[m][0], tg[m][1], tg[m][2]);
        if (was) { Expect(g[1][0] < 0.8 * g[0][0] && e[1][0] < e[0][0] * 1.02, "%s: less grain on the first frame (%.4f against %.4f), no further from the reference (%.4f against %.4f)", room.name, g[1][0], g[0][0], e[1][0], e[0][0]);
                   Expect(e[1][6] < e[0][6] * 1.03 + 0.001 && e[1][4] < e[0][4] * 1.05 + 0.001, "%s: the settled picture is the same (%.4f against %.4f), and the eighth frame no worse (%.4f against %.4f)", room.name, e[1][6], e[0][6], e[1][4], e[0][4]); }
        ++nr;
    }
    {   // what it costs: nothing once all is seen, and the most it can (every pixel young, as if the camera never stopped turning into new ground)
        Opt o; o.scene = 1; o.lights = 2; SetLights({ lamp, closet }, centre); double t[3][3]; const UINT f[3] = { 0, was, 255 };
        for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) { passes.settings.giYoung = f[k]; t[k][r] = RTime(in, o, false, 120); }
        auto mid = [](double* v) { std::sort(v, v + 3); return v[1]; }; const double a = mid(t[0]), b = mid(t[1]), c = mid(t[2]); printf("the indirect pass at %ux%u: without %.3f ms, with it and all seen %.3f ms, every pixel young %.3f ms\n", RW, RH, a, b, c); }
    passes.settings.giYoung = was; printf("\n%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures); return failures ? 1 : 0;
}
