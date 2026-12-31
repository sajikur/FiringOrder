// Firing Order GUI - cruscotto Windows per il simulatore "Firing Order" di Meenic (MIT).
// Il simulatore originale e' incluso senza modifiche: per aggiornarlo basta sostituire ../original/firing-order.cpp
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include <shlobj.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <condition_variable>
#include <map>
#include <random>

#define main firing_order_cli_main
#include "../original/firing-order.cpp"
#undef main
#include "aggiorna.h"

namespace gp = Gdiplus;
using gp::Color; using gp::RectF; using gp::PointF; using gp::Graphics;
using std::wstring;
typedef float F;

// ---------------------------------------------------------------- colori
static Color C(unsigned rgb, int a = 255) { return Color((BYTE)a, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb); }
enum : unsigned { BG = 0x17191A, PANEL = 0x212425, LINE = 0x383D3E, CREAM = 0xF1E8D2, MUTE = 0xA3A395, ORANGE = 0xFF5B1F,
                  AMBER = 0xFFB000, GREEN = 0x7FD069, BLUE = 0x6FB7D6, RED = 0xE5322D, DARK = 0x0E0F10 };
constexpr F DW = 1280, DH = 760;                       // misure di progetto, poi scalate alla finestra

// ---------------------------------------------------------------- schede dei motori
struct Card { const char* key; const wchar_t *name, *blurb; int group; std::vector<int> order; int shape; };
enum { SLine, STwoRow, SVee, SRadial, SRotary };
static const wchar_t* GROUPS[] = {L"Motori a V", L"Quattro, cinque e sei cilindri", L"Moto e stravaganti", L"Pesanti e volanti", L"Altri"};
static const std::vector<Card>& cards() {
    static const std::vector<Card> c = {
        {"Muscle V8", L"V8 muscle car", L"6,2 litri ad albero incrociato, scarichi stradali", 0, {1,8,4,3,6,5,7,2}, STwoRow},
        {"Supercharged V8", L"V8 da dragster", L"6,6 litri, compressore volumetrico e scarichi liberi", 0, {1,8,4,3,6,5,7,2}, STwoRow},
        {"Flat-plane V8", L"V8 ad albero piatto", L"4,5 litri da supercar, urla fino a 9.000 giri", 0, {1,5,3,7,4,8,2,6}, STwoRow},
        {"Exotic V10", L"V10 supercar", L"5,2 litri, due bancate da cinque cilindri", 0, {1,6,5,10,2,7,3,8,4,9}, STwoRow},
        {"Grand Tourer V12", L"V12 gran turismo", L"6,5 litri, vellutato, sei cilindri per lato", 0, {1,7,5,11,3,9,6,12,2,8,4,10}, STwoRow},
        {"Grand Prix V10", L"V10 da Gran Premio", L"3 litri da corsa, 18.500 giri", 0, {1,6,5,10,2,7,3,8,4,9}, STwoRow},
        {"Air-cooled Flat-six", L"Sei boxer ad aria", L"3,6 litri, ruvido, con ventola e punterie in evidenza", 1, {1,6,2,4,3,5}, STwoRow},
        {"Turbo Straight-six", L"Sei in linea turbo", L"3 litri, turbina grande e valvola di sfiato", 1, {1,5,3,6,2,4}, SLine},
        {"Rally Five-cylinder", L"Cinque cilindri rally", L"2,2 litri turbo, trillo zoppo, sfarfallii e botti", 1, {1,2,4,5,3}, SLine},
        {"Hot Hatch Four", L"Compatta sportiva", L"2 litri aspirato, 8.400 giri", 1, {1,3,4,2}, SLine},
        {"Boxer Four Turbo", L"Quattro boxer turbo", L"2,5 litri, collettori disuguali: ecco il borbottio", 1, {1,3,2,4}, STwoRow},
        {"1.9 TDI", L"1.9 TDI", L"1,9 litri diesel a iniettori-pompa, ticchettio e coppia subito", 1, {1,3,4,2}, SLine},
        {"2.0 TSI EA888", L"2.0 TSI", L"2 litri turbo EA888, turbina pronta e doppia frizione", 1, {1,3,4,2}, SLine},
        {"VW Type 1 Flat-four", L"Volkswagen boxer ad aria", L"1,6 litri raffreddato ad aria, borbotta e ticchetta", 1, {1,4,3,2}, STwoRow},
        {"Twin-rotor Rotary", L"Rotativo birotore", L"1,3 litri, due rotori, minimo scoppiettante", 2, {1,2}, SRotary},
        {"4-Rotor Wankel", L"Wankel a quattro rotori", L"2,6 litri, 9.500 giri, l'urlo di Le Mans", 2, {1,2,3,4}, SRotary},
        {"Cruiser V-twin", L"Bicilindrico cruiser", L"1,8 litri, V di 45 gradi, battito irregolare", 2, {1,2}, SVee},
        {"Superbike Four", L"Superbike", L"1 litro, 14.000 giri, scarico da gara", 2, {1,3,4,2}, SLine},
        {"Street Triple", L"Street Triple", L"Tre cilindri da 765 cc, ringhia in basso e urla in alto", 2, {1,2,3}, SLine},
        {"Two-stroke Dirt Bike", L"Cross due tempi", L"200 cc, monocilindrico con espansione", 2, {1}, SLine},
        {"Fart Engine", L"Motore scorreggione", L"100 cc a gas naturale, valvola lasca, niente marmitta", 2, {1}, SLine},
        {"Semi-truck Diesel", L"Camion diesel", L"13 litri turbo, ticchettio e fischio", 3, {1,5,3,6,2,4}, SLine},
        {"Radial Aircraft", L"Stellare aeronautico", L"30 litri, nove cilindri e una grande elica", 3, {1,3,5,7,9,2,4,6,8}, SRadial},
        {"Fighter-plane V12", L"V12 da caccia", L"27 litri sovralimentato, dodici scarichi aperti", 3, {1,12,5,8,3,10,6,7,2,11,4,9}, STwoRow},
    };
    return c;
}
static wstring widen(const std::string& s) { return wstring(s.begin(), s.end()); }

struct Item { int spec; wstring name, blurb; int group, shape; std::vector<int> order; RectF r; };
static std::vector<EngineSpec> specs;
static std::vector<Item> items;                        // nell'ordine mostrato
static void buildItems() {
    specs = makeEngines();
    std::vector<bool> used(specs.size(), false);
    for (auto& c : cards()) for (size_t i = 0; i < specs.size(); ++i) if (specs[i].name == c.key && !used[i]) {
        used[i] = true; items.push_back({(int)i, c.name, c.blurb, c.group, c.shape, c.order, {}});
    }
    for (size_t i = 0; i < specs.size(); ++i) if (!used[i]) {                  // motori aggiunti in futuro all'originale
        const bool rot = specs[i].kind == Kind::Rotary; std::vector<int> o; for (size_t k = 0; k < std::max<size_t>(1, rot ? specs[i].cyl.size() / 3 : specs[i].cyl.size()); ++k) o.push_back((int)k + 1);
        items.push_back({(int)i, widen(specs[i].name), widen(specs[i].blurb), 4, rot ? SRotary : SLine, o, {}});
    }
}

// ---------------------------------------------------------------- motore e audio (thread separato)
struct Trial { bool armed = false, run = false, clean = false; double t = 0, d = 0, tV = 0, t400 = 0; int newV = 0, new400 = 0; };
static double goalKmh(const EngineSpec& s) { return s.vmax >= 120 ? 100 : s.vmax >= 90 ? 60 : 30; }

struct Sound {
    std::mutex mx;
    std::unique_ptr<Engine> running, incoming, outgoing;
    Studio studio; AutoDriver driver; AudioOut audio;
    int cmdShift = 0; bool cmdIgnition = false, cmdNeutral = false;
    Telemetry shown; Trial trial; std::vector<float> recorded; bool recording = false;
    std::atomic<double> gas{0}, brake{0}, clutch{0}, cpu{0};
    std::atomic<bool> autoOn{false}, autoGear{false}, traction{true}, tooFast{false}, muted{false};
    float ring[4096]{}; int rpos = 0;
    double level = 0;
    // costruisce i motori senza bloccare la finestra
    std::thread loader; std::condition_variable cv; std::mutex lm; int wanted = -1; bool stop = false; bool live = true;
    std::thread silent; std::atomic<bool> silentRun{false};
    std::atomic<int> ready{-1}; int building = -1;

    void fill(float* out, int frames) {
        const auto t0 = std::chrono::steady_clock::now();
        std::unique_ptr<Engine> next;
        {
            std::lock_guard<std::mutex> l(mx);
            if (incoming && !outgoing) { next = std::move(incoming); }
            if (cmdShift) { if (running->userShift(cmdShift) == Engine::Shift::TooFast) tooFast = true; cmdShift = 0; }
            if (cmdIgnition) { running->toggleIgnition(); cmdIgnition = false; }
            if (cmdNeutral) { driver.reset(); running->neutral(); cmdNeutral = false; }
        }
        if (autoOn) driver.drive(*running, frames / (double)RATE);
        else { running->setThrottle(gas); running->setBrake(brake); running->setClutch(clutch); running->setAutomatic(autoGear); }
        running->setTraction(traction);
        if (next) {
            studio.render(*running, out, frames, 1, 0); driver.reset(); std::swap(running, next);
            std::lock_guard<std::mutex> l(mx); outgoing = std::move(next); level = 0; trial = Trial{};
        } else { const double to = muted ? std::max(0.0, level - 0.12) : std::min(1.0, level + 0.12); studio.render(*running, out, frames, level, to); level = to; }
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), dt = frames / (double)RATE;
        cpu = cpu * 0.95 + 0.05 * used / dt;
        std::lock_guard<std::mutex> l(mx);
        const Telemetry prev = shown; shown = running->telemetry();
        if (recording) recorded.insert(recorded.end(), out, out + frames * 2);
        for (int i = 0; i < frames; ++i) { ring[rpos] = 0.5f * (out[2 * i] + out[2 * i + 1]); rpos = (rpos + 1) & 4095; }
        if (running->spec.propeller) return;
        // cronometro: parte da fermo, si riarma quando ci si ferma
        Trial& q = trial; const double v = shown.kmh, goal = goalKmh(running->spec);
        if (v < 0.5) { if (!q.armed) { q.armed = true; q.run = false; } }
        else if (q.armed) { q = Trial{}; q.run = true; q.clean = !autoOn; }
        if (q.run) {
            if (autoOn) q.clean = false;
            q.t += dt; q.d += v / 3.6 * dt;
            if (!q.tV && v >= goal) { q.tV = q.t - dt * (v > prev.kmh ? (v - goal) / (v - prev.kmh) : 0); q.newV = 1; }
            if (!q.t400 && q.d >= 400) { q.t400 = q.t - (q.d - 400) / (v / 3.6); q.new400 = 1; q.run = false; }
            if (q.t > 90) q.run = false;
        }
    }
    void begin(int spec) {
        running = std::make_unique<Engine>(specs[spec]); running->start(); ready = spec; building = spec;
        std::string err;
        if (!audio.start([this](float* o, int n) { fill(o, n); }, err)) {          // niente scheda audio: si vede tutto, in silenzio
            live = false; silentRun = true;
            silent = std::thread([this] {
                flushDenormals(); std::vector<float> b(BLOCK * 2); auto t = std::chrono::steady_clock::now();
                while (silentRun) { fill(b.data(), BLOCK); t += std::chrono::microseconds(1000000LL * BLOCK / RATE); std::this_thread::sleep_until(t); }
            });
        }
        loader = std::thread([this] {
            flushDenormals();
            for (;;) {
                int w; { std::unique_lock<std::mutex> l(lm); cv.wait(l, [this] { return stop || wanted >= 0; }); if (stop) return; w = wanted; wanted = -1; }
                auto e = std::make_unique<Engine>(specs[w]); e->start();
                { std::lock_guard<std::mutex> l(lm); if (wanted >= 0) continue; }  // nel frattempo ne e' stato scelto un altro
                std::lock_guard<std::mutex> l(mx); incoming = std::move(e); ready = w;
            }
        });
    }
    void choose(int spec) { { std::lock_guard<std::mutex> l(lm); wanted = spec; building = spec; } cv.notify_one(); }
    void end() {
        { std::lock_guard<std::mutex> l(lm); stop = true; } cv.notify_one(); loader.join();
        if (live) audio.stop(); else { silentRun = false; silent.join(); }
    }
};
static Sound* S;

// ---------------------------------------------------------------- stato dell'applicazione
enum Id { None = 0, BIgn, BAuto, BGear, BTrac, BMic0, BMic1, BMic2, BUp, BDown, PClutch, PBrake, PGas, BRec, BVol, BHelp, BFull, BUpd, BAut,
          BTabDrive, BTabQuiz, BToast, QStart, QNext, QOpt0 = 100, LItem = 200 };
struct Hit { int id; RectF r; };
struct Quiz { int state = 0;   /* 0 invito, 1 ascolto, 2 risposta, 3 fine */
    int round = 0, score = 0, right = 0, streak = 0, answer = 0, pick = -1, gained = 0; double t = 0; std::vector<int> opt, pool; };
static struct App {
    HWND w = nullptr; int cw = 0, ch = 0; F s = 1, ox = 0, oy = 0;
    int cur = 0; int mode = 0; bool help = false, full = false; WINDOWPLACEMENT wp{};
    Telemetry t; Trial trial; float wave[4096]{};
    bool kGas = false, kBrake = false, kClutch = false; double latched = 0, blip = 0; int hot = 0, down = 0; F mx = 0, my = 0; double mPedal = 0;
    double vis = 0, needle = 0, needleV = 0, clock = 0, uiCpu = 0;
    wstring toast; double toastUntil = 0; bool toastFolder = false;
    double bestV = 0, best400 = 0; int quizBest = 0;
    std::vector<Hit> hits; Quiz q; std::mt19937 rng{std::random_device{}()};
    FILE* wav = nullptr; uint32_t wavN = 0; wstring folder, ini;
    double glow[24]{}; struct Puff { double x, y, r, a; }; std::vector<Puff> puffs;
    bool dirty = true;
} A;
static Aggiornatore agg; static bool aggAvvisato = false;
static const Item& item() { return items[A.cur]; }
static const EngineSpec& spec() { return specs[item().spec]; }

static wstring num(double v, int dec = 0) {
    wchar_t b[40]; swprintf(b, 40, L"%.*f", dec, v); wstring s = b; for (auto& c : s) if (c == L'.') c = L','; 
    if (s == L"-0" || s == L"-0,00") s.erase(0, 1);
    size_t p = s.find(L','); if (p == wstring::npos) p = s.size();
    const size_t neg = s[0] == L'-' ? 1 : 0; if (p > 3 + neg) s.insert(p - 3, L".");
    return s;
}
static void say(const wstring& s, bool folder = false, double sec = 4) { A.toast = s; A.toastUntil = A.clock + sec; A.toastFolder = folder; }

static double iniGet(const wchar_t* sec, const wchar_t* key) { wchar_t b[40]; GetPrivateProfileStringW(sec, key, L"0", b, 40, A.ini.c_str()); return _wtof(b); }
static void iniSet(const wchar_t* sec, const wchar_t* key, double v) { wchar_t b[40]; swprintf(b, 40, L"%.3f", v); WritePrivateProfileStringW(sec, key, b, A.ini.c_str()); }
static void loadBest() { wstring k = widen(spec().name); A.bestV = iniGet(k.c_str(), L"scatto"); A.best400 = iniGet(k.c_str(), L"m400"); }

// ---------------------------------------------------------------- registrazione WAV
static void wavHeader() {
    auto u32 = [](uint32_t v) { fwrite(&v, 4, 1, A.wav); }; auto u16 = [](uint16_t v) { fwrite(&v, 2, 1, A.wav); };
    fwrite("RIFF", 1, 4, A.wav); u32(36 + A.wavN); fwrite("WAVEfmt ", 1, 8, A.wav); u32(16); u16(1); u16(2); u32(RATE); u32(RATE * 4); u16(4); u16(16);
    fwrite("data", 1, 4, A.wav); u32(A.wavN);
}
static void wavPump(bool finish) {
    std::vector<float> r; { std::lock_guard<std::mutex> l(S->mx); if (finish) S->recording = false; r.swap(S->recorded); }
    if (!A.wav) return;
    std::vector<int16_t> p(r.size()); toPcm(r.data(), p.data(), (int)r.size()); fwrite(p.data(), 2, p.size(), A.wav); A.wavN += (uint32_t)(p.size() * 2);
    if (finish) { fseek(A.wav, 0, SEEK_SET); wavHeader(); fclose(A.wav); A.wav = nullptr; }
}
static void toggleRec() {
    if (A.wav) { wavPump(true); say(L"Registrazione salvata. Fai clic qui per aprire la cartella", true, 8); return; }
    CreateDirectoryW(A.folder.c_str(), nullptr);
    SYSTEMTIME n; GetLocalTime(&n); wchar_t b[80]; swprintf(b, 80, L" %04d-%02d-%02d %02d.%02d.%02d.wav", n.wYear, n.wMonth, n.wDay, n.wHour, n.wMinute, n.wSecond);
    A.wav = _wfopen((A.folder + L"\\" + item().name + b).c_str(), L"wb"); A.wavN = 0;
    if (!A.wav) { say(L"Non riesco a creare il file nella cartella Musica"); return; }
    wavHeader(); std::lock_guard<std::mutex> l(S->mx); S->recorded.clear(); S->recording = true; say(L"Registrazione avviata");
}

// ---------------------------------------------------------------- comandi
static void setAuto(bool on) {
    if (S->autoOn == on) return;
    S->autoOn = on; A.latched = 0; std::lock_guard<std::mutex> l(S->mx); S->cmdNeutral = true;
}
static void takeOver() { if (S->autoOn && A.mode == 0) { S->autoOn = false; say(L"Pilota automatico disinserito: guidi tu"); } }
static void choose(int i) {
    const int n = (int)items.size(); A.cur = (i % n + n) % n; A.latched = 0; A.trial = Trial{}; A.puffs.clear(); A.dirty = true; loadBest(); S->choose(item().spec);
}
static void gearCmd(int d) {
    if (spec().propeller) { say(L"Gli aerei non hanno il cambio: usa solo il gas"); return; }
    if (S->autoOn) takeOver();
    if (d > 0 && A.t.gear > 0 && A.t.gear < spec().gears && !S->autoGear && !A.t.shifting && !A.t.limiter && A.t.rpm > spec().redline * 0.94) say(L"Cambiata perfetta!", false, 1.2);
    std::lock_guard<std::mutex> l(S->mx); S->cmdShift = d;
}
static void quizAsk() {
    Quiz& q = A.q; if (q.pool.empty()) return;
    q.answer = q.pool.back(); q.pool.pop_back(); q.pick = -1; q.t = 0; q.state = 1; ++q.round;
    std::vector<int> o; for (int i = 0; i < (int)items.size(); ++i) if (i != q.answer) o.push_back(i);
    std::shuffle(o.begin(), o.end(), A.rng); o.resize(3); o.push_back(q.answer); std::shuffle(o.begin(), o.end(), A.rng); q.opt = o;
    S->autoOn = true; S->muted = false; choose(q.answer);
}
static void quizStart() {
    A.toastUntil = 0;
    A.q = Quiz{}; for (int i = 0; i < (int)items.size(); ++i) A.q.pool.push_back(i);
    std::shuffle(A.q.pool.begin(), A.q.pool.end(), A.rng); quizAsk();
}
static void quizPick(int k) {
    Quiz& q = A.q; if (q.state != 1 || k >= (int)q.opt.size()) return;
    q.pick = k; q.state = 2;
    if (q.opt[k] == q.answer) { ++q.right; ++q.streak; q.gained = (int)std::lround(100 - 70 * clampd((q.t - 2) / 18, 0, 1)) + 10 * std::min(5, q.streak - 1); q.score += q.gained; }
    else { q.streak = 0; q.gained = 0; }
}
static void quizNext() {
    Quiz& q = A.q; if (q.state != 2) return;
    if (q.round >= 10) { q.state = 3; S->muted = true; if (q.score > A.quizBest) { A.quizBest = q.score; iniSet(L"Quiz", L"record", q.score); q.gained = -1; } }
    else quizAsk();
}
static void setMode(int m) {
    if (A.mode == m) return;
    A.mode = m; A.dirty = true; A.latched = 0; S->muted = m == 1;
    if (A.wav) toggleRec();
    if (m == 1) A.q = Quiz{};
    else { S->autoOn = false; choose(A.cur); }
}
static void fullscreen() {
    A.full = !A.full; LONG_PTR st = GetWindowLongPtrW(A.w, GWL_STYLE);
    if (A.full) {
        A.wp.length = sizeof A.wp; GetWindowPlacement(A.w, &A.wp); MONITORINFO mi{}; mi.cbSize = sizeof mi; GetMonitorInfoW(MonitorFromWindow(A.w, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtrW(A.w, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW); auto& r = mi.rcMonitor;
        SetWindowPos(A.w, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
    } else { SetWindowLongPtrW(A.w, GWL_STYLE, st | WS_OVERLAPPEDWINDOW); SetWindowPlacement(A.w, &A.wp); SetWindowPos(A.w, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED); }
}
static void act(int id) {
    switch (id) {
        case BIgn: { std::lock_guard<std::mutex> l(S->mx); S->cmdIgnition = true; } break;
        case BAuto: setAuto(!S->autoOn); say(S->autoOn ? L"Pilota automatico: mettiti comodo e ascolta" : L"Guidi tu"); break;
        case BGear: if (spec().propeller) { say(L"Gli aerei non hanno il cambio: usa solo il gas"); break; }
                    S->autoGear = !S->autoGear; say(S->autoGear ? L"Cambio automatico: ti bastano gas e freno" : L"Cambio manuale: X sale, Z scala"); break;
        case BTrac: S->traction = !S->traction; say(S->traction ? L"Controllo di trazione inserito" : L"Controllo di trazione escluso: le ruote pattineranno"); break;
        case BMic0: case BMic1: case BMic2: S->studio.mic = id - BMic0; break;
        case BUp: gearCmd(1); break;
        case BDown: gearCmd(-1); break;
        case BRec: if (A.mode == 0) toggleRec(); break;
        case BHelp: A.help = !A.help; break;
        case BAut: { static double t[7]{}; static int n = 0; t[n % 7] = A.clock; ++n; if (n >= 7 && A.clock - t[n % 7] <= 3.5) { n = 0; MessageBoxW(A.w, L"Mario Spiezio", L"Ideato da", MB_OK); } break; } // sette clic sulla versione
        case BUpd: if (agg.stato == Aggiornatore::Disponibile) agg.installa(); else if (agg.stato != Aggiornatore::Pronta) agg.controlla(); break;
        case BFull: fullscreen(); break;
        case BTabDrive: setMode(0); break;
        case BTabQuiz: setMode(1); break;
        case BToast: if (A.toastFolder) ShellExecuteW(nullptr, L"open", A.folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL); else if (agg.stato == Aggiornatore::Disponibile) A.help = true; A.toastUntil = 0; break;
        case QStart: quizStart(); break;
        case QNext: quizNext(); break;
        default:
            if (id >= LItem) choose(id - LItem); else if (id >= QOpt0) quizPick(id - QOpt0);
    }
}

// ---------------------------------------------------------------- disegno: attrezzi
static gp::PrivateFontCollection* fonts; static gp::FontFamily* fam[3]; static bool famOk = false;
enum { Med = 0, Semi = 1, Body = 2 };
static void loadFonts(HINSTANCE h) {
    fonts = new gp::PrivateFontCollection;
    for (int i = 0; i < 3; ++i) { HRSRC r = FindResourceW(h, MAKEINTRESOURCEW(101 + i), RT_RCDATA); if (r) fonts->AddMemoryFont(LockResource(LoadResource(h, r)), (INT)SizeofResource(h, r)); }
    const wchar_t* n[3] = {L"Barlow Condensed Medium", L"Barlow Condensed SemiBold", L"Barlow Medium"}; int found = 0, k = fonts->GetFamilyCount();
    std::vector<gp::FontFamily> f(k); int got = 0; fonts->GetFamilies(k, f.data(), &got);
    for (int i = 0; i < 3; ++i) for (int j = 0; j < got; ++j) { wchar_t nm[LF_FACESIZE]; f[j].GetFamilyName(nm); if (!wcscmp(nm, n[i])) { fam[i] = new gp::FontFamily(n[i], fonts); ++found; } }
    famOk = found == 3;
}
static gp::Font* font(int f, F size) {
    static std::map<std::pair<int, int>, gp::Font*> m; auto& p = m[{f, (int)(size * 4)}];
    if (!p) p = famOk ? new gp::Font(fam[f], size, gp::FontStyleRegular, gp::UnitPixel) : new gp::Font(L"Segoe UI", size * 0.86f, f == Semi ? gp::FontStyleBold : gp::FontStyleRegular, gp::UnitPixel);
    return p;
}
static F textW(Graphics& g, const wstring& s, int f, F size) { RectF b; g.MeasureString(s.c_str(), (INT)s.size(), font(f, size), PointF(0, 0), gp::StringFormat::GenericTypographic(), &b); return b.Width; }
// y e' il centro verticale; al: -1 sinistra, 0 centro, 1 destra
static void text(Graphics& g, const wstring& s, int f, F size, F x, F y, Color c, int al = -1) {
    gp::StringFormat sf(gp::StringFormat::GenericTypographic()); sf.SetLineAlignment(gp::StringAlignmentCenter);
    sf.SetFormatFlags(sf.GetFormatFlags() | gp::StringFormatFlagsNoWrap | gp::StringFormatFlagsNoClip);
    sf.SetAlignment(al < 0 ? gp::StringAlignmentNear : al ? gp::StringAlignmentFar : gp::StringAlignmentCenter);
    gp::SolidBrush b(c); g.DrawString(s.c_str(), (INT)s.size(), font(f, size), PointF(x, y), &sf, &b);
}
static void rr(gp::GraphicsPath& p, RectF r, F d) {
    d = std::min(d * 2, std::min(r.Width, r.Height));
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90); p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90); p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90); p.CloseFigure();
}
static void box(Graphics& g, RectF r, F rad, Color c) { if (r.Width <= 0 || r.Height <= 0) return; gp::SolidBrush b(c); gp::GraphicsPath p; rr(p, r, rad); g.FillPath(&b, &p); }
static void frame(Graphics& g, RectF r, F rad, Color c, F w = 1) { gp::Pen pn(c, w); gp::GraphicsPath p; rr(p, r, rad); g.DrawPath(&pn, &p); }
static void disc(Graphics& g, F x, F y, F r, Color c) { gp::SolidBrush b(c); g.FillEllipse(&b, x - r, y - r, 2 * r, 2 * r); }
static void line(Graphics& g, F x0, F y0, F x1, F y1, Color c, F w = 1, bool round = false) { gp::Pen p(c, w); if (round) { p.SetStartCap(gp::LineCapRound); p.SetEndCap(gp::LineCapRound); } g.DrawLine(&p, x0, y0, x1, y1); }
static void halo(Graphics& g, F x, F y, F r, unsigned rgb, int a) {
    gp::GraphicsPath p; p.AddEllipse(x - r, y - r, 2 * r, 2 * r); gp::PathGradientBrush b(&p); b.SetCenterColor(C(rgb, a)); Color e = C(rgb, 0); int n = 1; b.SetSurroundColors(&e, &n); g.FillPath(&b, &p);
}
static void key(Graphics& g, const wstring& s, F right, F y) {
    const F w = std::max(20.f, textW(g, s, Semi, 13) + 12); RectF r(right - w, y - 10, w, 20); box(g, r, 4, C(0x2D3132)); frame(g, r, 4, C(0x4B5152)); text(g, s, Semi, 13, r.X + w / 2, y, C(MUTE), 0);
}
static bool inside(const RectF& r, F x, F y) { return x >= r.X && x < r.GetRight() && y >= r.Y && y < r.GetBottom(); }
static void hit(int id, RectF r) { A.hits.push_back({id, r}); }

// ---------------------------------------------------------------- quadranti
struct Dial { F x, y, r; double max, step, red; int div; wstring label, unit; int sub; };
static F ang(const Dial& d, double v) { return (F)(135 + 270 * clampd(v / d.max, 0, 1.02)); }
static double niceStep(double max, int most) { static const double k[] = {1,2,5,10,20,25,50,100,200,250,500,1000,2000,2500,5000}; for (double s : k) if (max / s <= most) return s; return 10000; }
static Dial tach() {
    const EngineSpec& s = spec(); const double st = niceStep(s.redline * 1.06, 10); const int dv = s.redline >= 4000 ? 1000 : 100;
    return {452, 318, 176, std::ceil(s.redline * 1.06 / st) * st, st, s.redline, dv, L"giri/min", dv == 1000 ? L"x 1.000" : L"x 100", 5};
}
static Dial speedo() {
    const EngineSpec& s = spec();
    if (s.propeller) { const double m = s.redline * 1.06 * s.propGear, st = niceStep(m, 9); return {800, 286, 138, std::ceil(m / st) * st, st, 1e9, 1, L"giri elica", L"", 5}; }
    const double m = s.vmax * 1.05, st = niceStep(m, 9); return {800, 286, 138, std::ceil(m / st) * st, st, 1e9, 1, L"km/h", L"", 2};
}
static void dialFace(Graphics& g, const Dial& d) {
    { gp::LinearGradientBrush b(PointF(d.x, d.y - d.r - 8), PointF(d.x, d.y + d.r + 8), C(0x8B9092), C(0x2A2D2E)); g.FillEllipse(&b, d.x - d.r - 7, d.y - d.r - 7, 2 * d.r + 14, 2 * d.r + 14); }
    disc(g, d.x, d.y, d.r + 3, C(0x0A0B0B));
    { gp::GraphicsPath p; p.AddEllipse(d.x - d.r, d.y - d.r, 2 * d.r, 2 * d.r); gp::PathGradientBrush b(&p); b.SetCenterColor(C(0x24282A)); Color e = C(DARK); int n = 1; b.SetSurroundColors(&e, &n); g.FillPath(&b, &p); }
    if (d.red < d.max) { gp::Pen p(C(RED), d.r * 0.055f); const F q = d.r * 0.925f, a0 = ang(d, d.red); g.DrawArc(&p, d.x - q, d.y - q, 2 * q, 2 * q, a0, ang(d, d.max) - a0); }
    const int n = (int)std::lround(d.max / d.step) * d.sub;
    for (int i = 0; i <= n; ++i) {
        const double v = d.step * i / d.sub, a = ang(d, v) * PI / 180; const bool M = i % d.sub == 0; const F r0 = d.r * (M ? 0.82f : 0.89f), r1 = d.r * 0.955f;
        line(g, d.x + r0 * (F)cos(a), d.y + r0 * (F)sin(a), d.x + r1 * (F)cos(a), d.y + r1 * (F)sin(a), C(CREAM, M ? 255 : 150), M ? 3.f : 1.3f);
        if (M) text(g, num(v / d.div, std::fabs(v / d.div - std::round(v / d.div)) > 0.01 ? 1 : 0), Semi, d.r * 0.155f, d.x + d.r * 0.67f * (F)cos(a), d.y + d.r * 0.67f * (F)sin(a), C(v >= d.red ? 0xFF7A66 : CREAM), 0);
    }
    text(g, d.label, Med, d.r * 0.12f, d.x, d.y - d.r * 0.36f, C(MUTE), 0);
    if (!d.unit.empty()) text(g, d.unit, Med, d.r * 0.09f, d.x, d.y - d.r * 0.25f, C(MUTE), 0);
}
static void needle(Graphics& g, const Dial& d, double v) {
    const double a = ang(d, v) * PI / 180; const F c = (F)cos(a), s = (F)sin(a), L = d.r * 0.86f, T = d.r * 0.2f, w = d.r * 0.026f;
    for (int k = 0; k < 2; ++k) {
        const F ox = k ? 0 : 3, oy = k ? 0 : 5; PointF p[4] = {{d.x + L * c + ox, d.y + L * s + oy}, {d.x - w * s + ox, d.y + w * c + oy}, {d.x - T * c + ox, d.y - T * s + oy}, {d.x + w * s + ox, d.y - w * c + oy}};
        gp::SolidBrush b(k ? C(ORANGE) : C(0, 110)); g.FillPolygon(&b, p, 4);
    }
    disc(g, d.x, d.y, d.r * 0.085f, C(0x3A3F40)); disc(g, d.x, d.y, d.r * 0.055f, C(0x151717));
}

// ---------------------------------------------------------------- il motore animato
static double cycleDeg() { return spec().kind == Kind::TwoStroke ? 360 : spec().kind == Kind::Rotary ? 1080 : 720; }
static bool labelPass = false;
// Un cilindro visto di lato: (x,y) asse dell'albero, dir = direzione, len = distanza della testa dall'asse.
static void cylinder(Graphics& g, F x, F y, F dir, F len, F bore, F stroke, double a, double cyc, bool on, int n) {
    const double ra = dir * PI / 180; const F q = len + 11; auto label = [&](unsigned c) { text(g, std::to_wstring(n), Semi, 14, x + q * (F)sin(ra), y - q * (F)cos(ra), C(c), 0); };
    if (labelPass) return label(MUTE);
    gp::Matrix m; g.GetTransform(&m); g.TranslateTransform(x, y); g.RotateTransform(dir);
    const double ph = cyc == 360 ? a * 2 : a;                       // due tempi: scoppio e scarico, poi lavaggio e compressione
    const F top = -len, p = stroke * (F)(1 - cos(a * PI / 180)) / 2, crown = top + 7 + p, ph2 = bore * 0.5f, wall = 3;
    unsigned col = ph < 180 ? ORANGE : ph < 360 ? 0x77756B : ph < 540 ? BLUE : 0x3D7F9E; int al = ph < 180 ? (int)(255 * exp(-a / (cyc == 360 ? 60 : 95))) : ph < 360 ? 120 : 130;
    if (!on) { col = 0x3A3F40; al = 90; }
    box(g, RectF(-bore / 2 - wall, top, bore + 2 * wall, stroke + ph2 + 10), 5, C(0x4A5051));     // canna
    { gp::SolidBrush b(C(0x111313)); g.FillRectangle(&b, -bore / 2, top + 4, bore, stroke + ph2 + 6); }
    { gp::SolidBrush b(C(col, al)); g.FillRectangle(&b, -bore / 2, top + 4, bore, crown - top - 4); }
    if (on && ph < 90) halo(g, 0, top + 6, bore * 1.1f, AMBER, (int)(230 * exp(-a / 35)));
    const F pinx = stroke / 2 * (F)sin(a * PI / 180), piny = -stroke / 2 * (F)cos(a * PI / 180);
    line(g, 0, crown + ph2 * 0.5f, pinx, piny, C(0x9BA0A0), std::max(3.f, bore * 0.13f), true);
    box(g, RectF(-bore / 2 + 1, crown, bore - 2, ph2), 3, C(0xC9C6B8)); line(g, -bore / 2 + 1, crown + 4, bore / 2 - 1, crown + 4, C(0x55595A), 1.3f);
    disc(g, 0, crown + ph2 * 0.55f, bore * 0.09f, C(0x55595A)); disc(g, pinx, piny, std::max(3.f, bore * 0.11f), C(0xE0DCCB));
    g.SetTransform(&m);
    if (on && ph < 100) label(AMBER);
}
static void engineArt(Graphics& g) {
    const EngineSpec& s = spec(); const Item& it = item(); const double cyc = cycleDeg(); const bool on = A.t.running;
    const F X0 = 272, W = 688, CX = X0 + W / 2; const int n = (int)it.order.size();
    auto phase = [&](int k) { double a = std::fmod(A.vis - s.cyl[k].fireDeg, cyc); return a < 0 ? a + cyc : a; };
    if (it.shape == SRotary) {
        const F step = n > 2 ? std::min(150.f, 640.f / n) : 210.f;
        for (int r = 0; r < n; ++r) {
            const F cx = CX + (r - (n - 1) / 2.f) * step, cy = 634, R = 58, e = 8.5f; const double sh = A.vis - r * 360.0 / n; const double th = (90 + sh) * PI / 180, al = th / 3; const double a = sh - 360 * std::floor(sh / 360);
            auto P = [&](double x, double y) { return PointF(cx + (F)y, cy + (F)x); };            // asse lungo in verticale
            PointF h[73]; for (int i = 0; i < 73; ++i) { const double f = i * PI / 36; h[i] = P((e * cos(3 * f) + (R + 1.5) * cos(f)), (e * sin(3 * f) + (R + 1.5) * sin(f))); }
            { gp::Pen p(C(0x5A6061), 9); p.SetLineJoin(gp::LineJoinRound); g.DrawPolygon(&p, h, 72); gp::SolidBrush b(C(0x111313)); g.FillPolygon(&b, h, 72); }
            if (on && a < 200) { gp::GraphicsPath cp; cp.AddPolygon(h, 72); g.SetClip(&cp, gp::CombineModeIntersect); halo(g, cx + R * 0.7f, cy + 14 * (F)(a / 120), 46, AMBER, (int)(255 * exp(-a / 75))); g.ResetClip(); }
            gp::GraphicsPath t; const double ox = e * cos(th), oy = e * sin(th);
            for (int k = 0; k < 3; ++k) { const double v0 = al + k * 2 * PI / 3, v1 = v0 + 2 * PI / 3, vm = (v0 + v1) / 2; t.AddCurve(std::array<PointF, 3>{P(ox + R * cos(v0), oy + R * sin(v0)), P(ox + R * 0.70 * cos(vm), oy + R * 0.70 * sin(vm)), P(ox + R * cos(v1), oy + R * sin(v1))}.data(), 3); }
            t.CloseFigure(); gp::SolidBrush b(C(0xC9C6B8)); g.FillPath(&b, &t); PointF c = P(ox, oy); disc(g, c.X, c.Y, 22, C(0x55595A)); disc(g, c.X, c.Y, 17, C(0xE0DCCB)); disc(g, cx, cy, 9, C(0x3A3F40));
            text(g, std::to_wstring(r + 1), Semi, 14, cx + (n == 2 && r ? 72 : -72), cy, C(on && a < 100 ? AMBER : MUTE), 0);
        }
    } else if (it.shape == SRadial) {
        const F cx = CX, cy = 634; for (int k = 0; k < n; ++k) cylinder(g, cx, cy, (F)((it.order[k] - 1) * 360.0 / n), 66, 24, 17, phase(k), cyc, on, it.order[k]);
        disc(g, cx, cy, 23, C(0x4A5051)); disc(g, cx, cy, 19, C(0x1B1D1E)); const double a = A.vis * PI / 180; line(g, cx, cy, cx + 11 * (F)sin(a), cy - 11 * (F)cos(a), C(0xE0DCCB), 6, true);
    } else if (it.shape == SVee) {
        box(g, RectF(CX - 34, 670, 68, 42), 20, C(0x34393A)); for (int k = 0; k < 2; ++k) cylinder(g, CX, 692, k ? -22.5f : 22.5f, 126, 34, 36, phase(k), cyc, on, k + 1);
    } else {
        const bool two = it.shape == STwoRow; const int cols = two ? n / 2 : n; const F pitch = std::min(100.f, 600.f / cols), bore = std::min(two ? 42.f : 56.f, pitch * 0.62f), y = two ? 634.f : 690.f;
        const F x0 = CX - pitch * (cols - 1) / 2, half = pitch * (cols - 1) / 2 + 40;
        box(g, RectF(CX - half, y - 7, 2 * half, 14), 7, C(0x34393A)); { const F k = (F)std::sin(A.vis * PI / 180) * 4; line(g, CX - half + 8, y + k, CX + half - 8, y + k, C(0x565C5D), 2); }
        // Quali numeri stanno sulla stessa bancata lo dice il simulatore (o la numerazione alternata dei V8 americani).
        std::map<int, int> pos;
        for (int k = 0; k < n; ++k) { const int c = it.order[k]; pos[c] = 0; }
        const bool odd = two && (it.order[1] == 8 || (n == 4 && it.order[1] == 3));       // dispari da un lato, pari dall'altro
        for (int k = 0; k < n; ++k) {
            const int c = it.order[k] - 1; const int row = !two ? 0 : odd ? c % 2 : c / cols, col = !two ? c : odd ? c / 2 : c % cols;
            cylinder(g, x0 + pitch * col + (two ? (row ? 5.f : -5.f) : 0), y, row ? 180.f : 0.f, two ? 66.f : 124.f, bore, two ? 24.f : 46.f, phase(k), cyc, on, it.order[k]);
        }
        if (s.flap) for (auto& p : A.puffs) disc(g, (F)p.x, (F)p.y, (F)p.r, C(0x9BC45A, (int)(p.a * 90)));
    }
    if (labelPass) return;
    // la linea degli scoppi: un giro completo del ciclo, una tacca per ogni accensione
    const F lx = X0 + 18, lw = W - 36, ly = 731; line(g, lx, ly, lx + lw, ly, C(0x4B5152), 2);
    std::vector<double> seen; const F cur = lx + lw * (F)(std::fmod(A.vis, cyc) / cyc);
    for (auto& c : s.cyl) { const double a = std::fmod(A.vis - c.fireDeg + cyc, cyc); const F x = lx + lw * (F)(c.fireDeg / cyc); const F k = on ? (F)exp(-a / 70) : 0; disc(g, x, ly, 4 + 4 * k, k > 0.15f ? C(AMBER) : C(0x8A6A4C)); }
    line(g, cur, ly - 8, cur, ly + 8, C(CREAM), 2);
}

// ---------------------------------------------------------------- suono in diretta
static void scope(Graphics& g, RectF r, int samples, F lw) {
    int st = 0; for (int i = 0; i < 4096 - samples - 1 && i < 1400; ++i) if (A.wave[i] <= 0 && A.wave[i + 1] > 0) { st = i; break; }
    const int n = std::min((int)r.Width, 500); std::vector<PointF> p(n); 
    float pk = 0.12f; for (float v : A.wave) pk = std::max(pk, std::fabs(v)); static float gain = 0.3f; gain += (pk - gain) * 0.08f;
    for (int i = 0; i < n; ++i) p[i] = PointF(r.X + r.Width * i / (n - 1), r.Y + r.Height / 2 - (F)clampd(A.wave[st + i * samples / n] / gain, -1, 1) * r.Height * 0.46f);
    gp::Pen q(C(ORANGE), lw); q.SetLineJoin(gp::LineJoinRound); g.DrawLines(&q, p.data(), n);
}
static void spectrum(Graphics& g, RectF r, int bars) {
    static std::vector<float> hold; if ((int)hold.size() != bars) hold.assign(bars, 0);
    constexpr int N = 4096; static std::vector<float> re(N), im(N); static std::vector<float> win; if (win.empty()) for (int i = 0; i < N; ++i) win.push_back(0.5f - 0.5f * (float)cos(2 * PI * i / N));
    for (int i = 0; i < N; ++i) { re[i] = A.wave[i] * win[i]; im[i] = 0; }
    for (int i = 1, j = 0; i < N; ++i) { int b = N >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) std::swap(re[i], re[j]); }
    for (int len = 2; len <= N; len <<= 1) { const float wr = (float)cos(-2 * PI / len), wi = (float)sin(-2 * PI / len);
        for (int i = 0; i < N; i += len) { float cr = 1, ci = 0; for (int k = 0; k < len / 2; ++k) { const int a = i + k, b = a + len / 2; const float x = re[b] * cr - im[b] * ci, y = re[b] * ci + im[b] * cr; re[b] = re[a] - x; im[b] = im[a] - y; re[a] += x; im[a] += y; const float t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t; } } }
    const F bw = r.Width / bars;
    for (int b = 0; b < bars; ++b) {
        const double f0 = 25 * std::pow(400.0, b / (double)bars), f1 = 25 * std::pow(400.0, (b + 1) / (double)bars); const int i0 = std::max(1, (int)(f0 * N / RATE)), i1 = std::max(i0 + 1, (int)(f1 * N / RATE)); float m = 0;
        for (int i = i0; i < i1; ++i) m = std::max(m, re[i] * re[i] + im[i] * im[i]);
        const float db = (float)clampd((10 * std::log10(m + 1e-9) + 12) / 55, 0.02, 1); hold[b] = std::max(db, hold[b] - 0.02f);
        gp::SolidBrush br(C(b * 3 < bars ? ORANGE : b * 3 < 2 * bars ? AMBER : CREAM, 220)); g.FillRectangle(&br, r.X + b * bw, r.GetBottom() - r.Height * hold[b], bw - 2, r.Height * hold[b]);
    }
}

// ---------------------------------------------------------------- parte fissa dello schermo (ridisegnata solo quando cambia)
static void panel(Graphics& g, RectF r) { box(g, r, 10, C(PANEL)); }
static void miniLayout(Graphics& g, const Item& it, F right, F y, Color c) {
    const int n = (int)it.order.size(); const F d = 5.5f, r = 1.9f;
    if (it.shape == SRadial) { for (int i = 0; i < n; ++i) disc(g, right - 8 + 7 * (F)sin(i * 2 * PI / n), y - 7 * (F)cos(i * 2 * PI / n), 1.6f, c); return; }
    if (it.shape == SRotary) { for (int i = 0; i < (int)it.order.size(); ++i) { const F x = right - 4 - i * 13; PointF p[3] = {{x, y - 5}, {x - 5, y + 4}, {x + 5, y + 4}}; gp::SolidBrush b(c); g.FillPolygon(&b, p, 3); } return; }
    if (it.shape == SLine) { for (int i = 0; i < n; ++i) disc(g, right - 2 - i * d, y, r, c); return; }
    for (int i = 0; i < n; ++i) disc(g, right - 2 - (i / 2) * d, y + (i % 2 ? 3.2f : -3.2f), r, c);
}
static const F LX = 16, LW = 240, RX = 976, RW = 288;
static void layoutList() {
    F y = 74; int grp = -1; int gr = 0, ug = -1; for (auto& it : items) if (it.group != ug) { ug = it.group; ++gr; } const F h = std::min(28.8f, (664.f - gr * 28.f) / std::max<size_t>(1, items.size()));
    for (auto& it : items) { if (it.group != grp) { y += grp < 0 ? 0 : 6; grp = it.group; y += 22; } it.r = RectF(LX + 6, y, LW - 12, h); y += h; }
}
static const RectF GClu(988, 296, 62, 116), GBra(1058, 296, 62, 116), GGas(1128, 296, 62, 116);
static void drawStatic(Graphics& g) {
    g.Clear(C(BG)); if (A.mode == 1) return;
    panel(g, RectF(LX, 64, LW, 680)); int grp = -1;
    for (auto& it : items) if (it.group != grp) { grp = it.group; text(g, GROUPS[grp], Med, 14, LX + 16, it.r.Y - 11, C(MUTE)); }
    text(g, item().name, Semi, 34, 276, 82, C(CREAM)); text(g, item().blurb, Body, 15, 277, 108, C(MUTE));
    dialFace(g, tach()); dialFace(g, speedo());
    text(g, L"potenza", Med, 14, 694, 477, C(MUTE), 0); text(g, L"coppia", Med, 14, 800, 477, C(MUTE), 0); text(g, L"aspirazione", Med, 14, 906, 477, C(MUTE), 0);
    panel(g, RectF(272, 516, 688, 228));
    text(g, item().shape == SRotary ? (item().order.size() == 2 ? wstring(L"Due rotori") : item().order.size() == 4 ? wstring(L"Quattro rotori") : std::to_wstring(item().order.size()) + L" rotori") : item().order.size() == 1 ? wstring(L"Un cilindro") : wstring(L"Ordine di scoppio"), Med, 15, 290, 534, C(MUTE));
    if (item().shape != SRotary) {
        if (item().order.size() > 1) { F x = 402; const F step = std::min(23.f, 246.f / item().order.size()); for (int o : item().order) { text(g, std::to_wstring(o), Semi, 16, x, 534, C(CREAM), 0); x += step; } }
        const wchar_t* two[] = {L"Scoppio", L"Scarico", L"Aspirazione", L"Compressione"}; const unsigned col[] = {ORANGE, 0x77756B, BLUE, 0x3D7F9E}; F x = 944;
        for (int i = 3; i >= 0; --i) { x -= textW(g, two[i], Med, 13); text(g, two[i], Med, 13, x, 534, C(MUTE)); disc(g, x - 9, 534.5f, 4, C(col[i])); x -= 27; }
    }
    panel(g, RectF(RX, 64, RW, 208)); panel(g, RectF(RX, 284, RW, 176)); panel(g, RectF(RX, 472, RW, 124)); panel(g, RectF(RX, 608, RW, 136));
    text(g, L"Frizione", Med, 13, GClu.X + 31, 426, C(MUTE), 0); text(g, L"Freno", Med, 13, GBra.X + 31, 426, C(MUTE), 0); text(g, L"Gas", Med, 13, GGas.X + 31, 426, C(MUTE), 0);
    text(g, L"Marce", Med, 13, 1226, 426, C(MUTE), 0); labelPass = true; engineArt(g); labelPass = false;
}

// ---------------------------------------------------------------- parte viva
static void button(Graphics& g, int id, RectF r, const wstring& s, bool on, F size = 16, const wstring& k = L"") {
    const bool h = A.hot == id; box(g, r, 6, C(on ? CREAM : h ? 0x3A3F40 : 0x2D3132)); 
    text(g, s, Semi, size, r.X + r.Width / 2, r.Y + r.Height / 2, C(on ? 0x17191A : CREAM), 0); if (!k.empty()) key(g, k, r.GetRight() - 8, r.Y + r.Height / 2); hit(id, r);
}
static void toggle(Graphics& g, int id, F y, const wstring& s, const wstring& k, bool on, bool enabled = true) {
    RectF r(RX + 6, y - 16, RW - 12, 32); if (A.hot == id) box(g, r, 6, C(0x2D3132));
    RectF t(RX + 14, y - 9, 34, 18); box(g, t, 9, C(on && enabled ? ORANGE : 0x44494A)); disc(g, on && enabled ? t.GetRight() - 9 : t.X + 9, y, 7, C(CREAM, enabled ? 255 : 90));
    text(g, s, Med, 17, RX + 60, y, C(enabled ? CREAM : 0x6B6F6B)); key(g, k, RX + RW - 14, y); hit(id, r);
}
static void pedal(Graphics& g, int id, RectF r, double v, unsigned col, const wstring& k) {
    box(g, r, 7, C(0x141617)); if (A.hot == id || A.down == id) frame(g, r, 7, C(0x6B7172)); const F h = (r.Height - 6) * (F)clampd(v, 0, 1);
    if (h > 1) box(g, RectF(r.X + 3, r.GetBottom() - 3 - h, r.Width - 6, h), 5, C(col)); 
    const F w = 24; RectF q(r.X + r.Width / 2 - w / 2, r.Y + 8, w, 20); box(g, q, 4, C(0x2D3132, 230)); text(g, k, Semi, 13, r.X + r.Width / 2, q.Y + 10, C(CREAM), 0); hit(id, r);
}
static void header(Graphics& g) {
    text(g, L"FIRING ORDER", Semi, 26, 18, 32, C(CREAM));
    auto tab = [&](int id, F x, F w, const wchar_t* s, bool on) { RectF r(x, 14, w, 36); if (on) box(g, r, 6, C(0x2D3132)); text(g, s, on ? Semi : Med, 18, x + w / 2, 32, C(on || A.hot == id ? CREAM : MUTE), 0); if (on) box(g, RectF(x + 12, 47, w - 24, 3), 1.5f, C(ORANGE)); hit(id, r); };
    tab(BTabDrive, 272, 90, L"Guida", A.mode == 0); tab(BTabQuiz, 368, 176, L"Indovina il motore", A.mode == 1);
    // volume
    const double v = S->studio.volume; text(g, L"Volume", Med, 15, 838, 32, C(MUTE), 1); box(g, RectF(850, 29, 110, 6), 3, C(0x3A3F40)); box(g, RectF(850, 29, 110 * (F)clampd(v / 1.5, 0, 1), 6), 3, C(ORANGE)); disc(g, 850 + 110 * (F)clampd(v / 1.5, 0, 1), 32, 8, C(CREAM)); hit(BVol, RectF(840, 14, 130, 36));
    if (A.mode == 0) { const bool rec = A.wav != nullptr; RectF r(976, 15, 110, 34); box(g, r, 6, C(rec ? 0x5A1D1B : A.hot == BRec ? 0x3A3F40 : 0x2D3132)); disc(g, 994, 32, 6, C(RED, rec && std::fmod(A.clock, 1) > 0.5 ? 90 : 255));
        const int sec = (int)(A.wavN / (RATE * 4)); wchar_t b[16]; swprintf(b, 16, L"%d:%02d", sec / 60, sec % 60); text(g, rec ? b : L"Registra", Semi, 16, 1008, 32, C(CREAM)); hit(BRec, r); }
    button(g, BFull, RectF(1094, 15, 108, 34), A.full ? L"Riduci" : L"Schermo intero", false, 15); if (agg.stato == Aggiornatore::Disponibile && !A.help) { RectF r(1210, 15, 54, 34); box(g, r, 6, C(ORANGE)); text(g, L"Novità", Semi, 15, 1237, 32, C(0x17191A), 0); hit(BHelp, r); } else button(g, BHelp, RectF(1210, 15, 54, 34), L"Aiuto", A.help, 15);
}
static wstring secs(double t) { return t > 0 ? num(t, 2) + L" s" : L"\u2013"; }

static void slowDrive(Graphics& g) {
    const EngineSpec& s = spec();
    for (int i = 0; i < (int)items.size(); ++i) {
        auto& it = items[i]; const bool on = i == A.cur; if (on || A.hot == LItem + i) box(g, RectF(it.r.X, it.r.Y + 1, it.r.Width, it.r.Height - 2), 5, C(on ? CREAM : 0x2D3132));
        text(g, it.name, on ? Semi : Med, std::min(18.f, it.r.Height * 0.72f), it.r.X + 10, it.r.Y + it.r.Height / 2, C(on ? 0x17191A : CREAM)); miniLayout(g, it, it.r.GetRight() - 10, it.r.Y + it.r.Height / 2, C(on ? 0x17191A : 0x7C8178)); hit(LItem + i, it.r);
    }
    toggle(g, BAuto, 178, L"Pilota automatico", L"A", S->autoOn); toggle(g, BGear, 212, L"Cambio automatico", L"G", S->autoGear, !s.propeller); toggle(g, BTrac, 246, L"Controllo di trazione", L"T", S->traction, !s.propeller);
    { auto b = [&](int id, F y, const wchar_t* k, bool up) { RectF r(1200, y, 52, 55); box(g, r, 7, C(A.down == id ? 0x55595A : A.hot == id ? 0x3A3F40 : 0x2D3132)); const F cx = 1226, cy = y + 18, k2 = up ? -6.f : 6.f; PointF p[3] = {{cx, cy + k2}, {cx - 9, cy - k2}, {cx + 9, cy - k2}}; gp::SolidBrush br(C(s.propeller ? 0x6B6F6B : CREAM)); g.FillPolygon(&br, p, 3); text(g, k, Semi, 14, cx, y + 41, C(MUTE), 0); hit(id, r); };
      b(BUp, 296, L"X", true); b(BDown, 357, L"Z", false); }
    { double thr = A.latched; text(g, thr > 0 ? L"Gas bloccato al " + num(thr * 100) + L"%: 0 per lasciarlo" : L"Spazio: colpo di gas.  1-9: gas fisso", Body, 13, RX + RW / 2, 446, C(thr > 0 ? AMBER : MUTE), 0); }
    const wchar_t* mic[] = {L"Fuori", L"Vano motore", L"Abitacolo"}; const F mw[] = {66, 104, 90}; F x = RX + 8; for (int i = 0; i < 3; ++i) { button(g, BMic0 + i, RectF(x, 616, mw[i], 30), mic[i], S->studio.mic == i, 15); x += mw[i] + 6; }
}
static void drawDrive(Graphics& g) {
    const EngineSpec& s = spec(); const Telemetry& t = A.t;
    // spie di cambiata
    for (int i = 0; i < 12; ++i) {
        const double at = 0.62 + 0.36 * i / 11; const bool blink = t.limiter && std::fmod(A.clock, 0.12) < 0.06; const bool on = t.limiter ? blink : t.rpm / s.redline >= at; const unsigned c = i < 5 ? GREEN : i < 9 ? AMBER : RED; const F x = 726 + i * 20.f;
        if (on) halo(g, x, 86, 13, c, 130);
        disc(g, x, 86, 6.5f, on ? C(c) : C(0x303435));
    }
    // contagiri
    const Dial d = tach(); needle(g, d, A.needle);
    text(g, num(std::round(t.rpm / 10) * 10), Semi, 30, d.x, d.y + d.r * 0.34f, C(CREAM), 0);
    { RectF r(d.x - 27, d.y + d.r * 0.5f, 54, 58); box(g, r, 6, C(0x050606)); frame(g, r, 6, C(0x4B5152)); const bool up = !s.propeller && t.gear > 0 && t.gear < s.gears && t.rpm > s.redline * 0.93;
      text(g, s.propeller ? L"\u2013" : t.gear ? std::to_wstring(t.gear) : L"N", Semi, 50, d.x, r.Y + 29, C(up ? GREEN : ORANGE), 0); }
    // tachimetro
    const Dial q = speedo(); const double sv = s.propeller ? t.rpm * s.propGear : t.kmh; needle(g, q, A.needleV); text(g, num(sv), Semi, 34, q.x, q.y + q.r * 0.46f, C(CREAM), 0);
    // strumenti minori
    auto read = [&](F x, const wstring& v) { text(g, v, Semi, 22, x, 456, C(CREAM), 0); };
    read(694, num(t.kw * 1.35962) + L" CV"); read(800, num(t.nm) + L" Nm"); read(906, num(t.map * 1.013, 2) + L" bar");
    { const F gx = 660, gw = 280, mid = gx + gw / 2; box(g, RectF(gx, 497, gw, 6), 3, C(0x303435)); const F e = (F)clampd(t.g / 1.6, -1, 1) * gw / 2; { gp::SolidBrush b(C(e > 0 ? GREEN : AMBER)); g.FillRectangle(&b, std::min(mid, mid + e), 497.f, std::fabs(e), 6.f); } line(g, mid, 493, mid, 507, C(CREAM), 2); text(g, num(t.g, 2) + L" g", Med, 14, gx - 8, 500, C(MUTE), 1); }
    // sequenza degli scoppi
    if (item().order.size() > 1 && item().shape != SRotary) { F x = 402; const F step = std::min(23.f, 246.f / item().order.size()); const double cyc = cycleDeg();
        size_t last = 0; double least = 1e9; for (size_t k = 0; k < item().order.size(); ++k) { double a = std::fmod(A.vis - s.cyl[k].fireDeg, cyc); if (a < 0) a += cyc; if (a < least) { least = a; last = k; } }
        for (size_t k = 0; k < item().order.size(); ++k) { const bool on = t.running && k == last; if (on) disc(g, x, 534, 11, C(ORANGE)); if (on) text(g, std::to_wstring(item().order[k]), Semi, 16, x, 534, C(0x17191A), 0); x += step; } }
    engineArt(g);
    // accensione
    { const F cx = RX + 52, cy = 112; const bool h = A.hot == BIgn; if (t.running) halo(g, cx, cy, 50, ORANGE, 110); disc(g, cx, cy, 36, C(0x4B5152)); disc(g, cx, cy, 33, C(A.down == BIgn ? 0x8E1E16 : h ? 0xD93A2B : 0xB92A1E)); text(g, t.running ? L"STOP" : L"START", Semi, 18, cx, cy, C(CREAM), 0); hit(BIgn, RectF(cx - 36, cy - 36, 72, 72)); }
    wstring st = S->ready != S->building ? L"Preparo il motore" : t.running ? L"Motore acceso" : L"Motore spento", st2 = L"Accensione"; unsigned sc = MUTE;
    if (t.launch) { st2 = L"Launch control: lascia il freno!"; sc = AMBER; } else if (std::fabs(t.slip) > 0.3 && t.kmh > 1) { st2 = t.slip > 0 ? L"Le ruote pattinano" : L"Ruote bloccate"; sc = 0xFF7A66; }
    else if (t.traction) { st2 = L"Controllo di trazione al lavoro"; sc = AMBER; } else if (t.limiter) { st2 = L"Limitatore: sali di marcia"; sc = 0xFF7A66; } else if (t.clutchSlip) st2 = L"La frizione slitta";
    text(g, st, Semi, 21, RX + 104, 102, C(CREAM)); if (sc == MUTE && st2 == L"Accensione") { key(g, L"E", RX + 124, 125); text(g, st2, Med, 15, RX + 132, 125, C(MUTE)); } else text(g, st2, Med, 15, RX + 104, 125, C(sc));
    // pedali e cambio
    pedal(g, PClutch, GClu, 1 - t.clutch, BLUE, L"V"); pedal(g, PBrake, GBra, t.brake, RED, L"S"); pedal(g, PGas, GGas, t.throttle, GREEN, L"W");
    // cronometro
    if (s.propeller) { text(g, L"Cronometro", Semi, 18, RX + 14, 490, C(CREAM)); text(g, L"Riservato ai mezzi con le ruote.", Body, 14, RX + 14, 520, C(MUTE)); text(g, L"Qui goditi il rullaggio.", Body, 14, RX + 14, 540, C(MUTE)); }
    else {
        const Trial& r = A.trial; text(g, L"Cronometro", Semi, 18, RX + 14, 490, C(CREAM)); text(g, r.run ? num(r.t, 1) + L" s" : r.armed ? L"pronto: parti!" : L"fermati per ripartire", r.run ? Semi : Med, r.run ? 18.f : 14.f, RX + RW - 14, 490, C(r.run ? ORANGE : r.armed ? GREEN : MUTE), 1);
        text(g, L"ora", Med, 13, RX + 194, 514, C(MUTE), 1); text(g, L"record", Med, 13, RX + RW - 14, 514, C(MUTE), 1);
        auto row = [&](F y, const wstring& n, double v, double b) { text(g, n, Med, 17, RX + 14, y, C(CREAM)); text(g, secs(v), Semi, 19, RX + 194, y, C(v > 0 && r.clean && v <= b + 1e-3 ? GREEN : CREAM), 1); text(g, secs(b), Semi, 19, RX + RW - 14, y, C(AMBER), 1); };
        row(538, L"0\u2013" + num(goalKmh(s)) + L" km/h", r.tV, A.bestV); row(570, L"400 metri", r.t400, A.best400);
    }
    // microfono e suono
    scope(g, RectF(RX + 12, 650, RW - 24, 48), 1800, 1.6f); spectrum(g, RectF(RX + 12, 702, RW - 24, 34), 44);
}

static void drawQuiz(Graphics& g) {
    Quiz& q = A.q; const F cx = DW / 2;
    if (q.state == 0 || q.state == 3) {
        panel(g, RectF(300, 150, 680, 470));
        if (q.state == 0) {
            text(g, L"Riconosci un motore a orecchio?", Semi, 44, cx, 232, C(CREAM), 0);
            text(g, L"Dieci motori misteriosi, guidati dal pilota automatico.", Body, 19, cx, 300, C(MUTE), 0); text(g, L"Quattro risposte possibili: prima rispondi, più punti fai.", Body, 19, cx, 328, C(MUTE), 0); text(g, L"Le risposte giuste di fila valgono di più.", Body, 19, cx, 356, C(MUTE), 0);
        } else {
            text(g, num(q.score) + L" punti", Semi, 76, cx, 240, C(ORANGE), 0); text(g, num(q.right) + L" motori riconosciuti su 10", Semi, 24, cx, 312, C(CREAM), 0);
            text(g, q.gained == -1 ? L"Nuovo record!" : q.right >= 8 ? L"Orecchio da meccanico." : q.right >= 5 ? L"Niente male: ancora un giro in officina e ci sei." : L"Fai un giro in Guida, ascoltali tutti e riprova.", Body, 18, cx, 352, C(q.gained == -1 ? GREEN : MUTE), 0);
        }
        if (A.quizBest) text(g, L"Record: " + num(A.quizBest) + L" punti", Med, 18, cx, 420, C(AMBER), 0);
        RectF r(cx - 110, 470, 220, 60); box(g, r, 8, C(A.hot == QStart ? 0xFF7A45 : ORANGE)); text(g, q.state ? L"Rigioca" : L"Comincia", Semi, 26, cx, 500, C(0x17191A), 0); hit(QStart, r); text(g, L"oppure premi Invio", Med, 15, cx, 552, C(MUTE), 0); return;
    }
    text(g, L"Motore " + num(q.round) + L" di 10", Semi, 22, 120, 92, C(CREAM)); text(g, num(q.score) + L" punti", Semi, 22, 1160, 92, C(ORANGE), 1); if (q.streak > 1) text(g, num(q.streak) + L" di fila", Med, 17, 1040, 92, C(GREEN), 1);
    panel(g, RectF(120, 114, 1040, 300)); scope(g, RectF(144, 130, 992, 170), 2400, 2.4f); spectrum(g, RectF(144, 312, 992, 88), 90);
    if (q.state == 1) { const F left = (F)(1 - clampd((q.t - 2) / 18, 0, 1)); box(g, RectF(120, 424, 1040, 6), 3, C(0x303435)); box(g, RectF(120, 424, 1040 * left, 6), 3, C(AMBER)); text(g, A.t.running ? L"Che motore è?" : L"Si sta avviando\u2026", Semi, 28, cx, 462, C(CREAM), 0); }
    else { const bool ok = q.opt[q.pick] == q.answer; text(g, ok ? L"Giusto! +" + num(q.gained) : L"No, era: " + items[q.answer].name, Semi, 28, cx, 448, C(ok ? GREEN : 0xFF7A66), 0); text(g, items[q.answer].blurb, Body, 16, cx, 476, C(MUTE), 0); }
    for (int i = 0; i < (int)q.opt.size(); ++i) {
        RectF r(120 + (i % 2) * 526.f, 500 + (i / 2) * 82.f, 514, 70); const bool good = q.state == 2 && q.opt[i] == q.answer, bad = q.state == 2 && i == q.pick && !good, h = q.state == 1 && A.hot == QOpt0 + i;
        box(g, r, 8, good ? C(0x35592C) : bad ? C(0x5A1D1B) : C(h ? 0x3A3F40 : 0x2A2E2F)); key(g, std::to_wstring(i + 1), r.X + 42, r.Y + 35); text(g, items[q.opt[i]].name, Semi, 25, r.X + 62, r.Y + 35, C(q.state == 2 && !good && !bad ? 0x7C8178 : CREAM)); if (q.state == 1) hit(QOpt0 + i, r);
    }
    if (q.state == 2) { RectF r(cx - 110, 678, 220, 50); box(g, r, 8, C(A.hot == QNext ? 0xFF7A45 : ORANGE)); text(g, q.round >= 10 ? L"Vedi il risultato" : L"Avanti", Semi, 22, cx, 703, C(0x17191A), 0); hit(QNext, r); }
    else text(g, L"Fai clic sulla risposta o premi 1, 2, 3, 4", Med, 15, cx, 700, C(MUTE), 0);
}
static void drawHelp(Graphics& g) {
    { gp::SolidBrush b(C(0x0A0B0B, 215)); g.FillRectangle(&b, -4000.f, -4000.f, 9000.f, 9000.f); } A.hits.clear(); { using Ag = Aggiornatore; const int st = agg.stato; if (st != Ag::Pronta && st != Ag::Scarico && st != Ag::Controllo) hit(BUpd, RectF(778, 104, 240, 40)); hit(BAut, RectF(738, 146, 282, 20)); } hit(BHelp, RectF(-4000, -4000, 9000, 9000));
    panel(g, RectF(230, 80, 820, 600)); text(g, L"Come si guida", Semi, 36, 262, 124, C(CREAM));
    { using Ag = Aggiornatore; const int st = agg.stato; const RectF r(778, 104, 240, 40); wstring v, e; { std::lock_guard<std::mutex> l(agg.mx); v = agg.versione; e = agg.errore; } const bool hot = st == Ag::Disponibile;
      box(g, r, 6, C(hot ? ORANGE : A.hot == BUpd ? 0x3A3F40 : 0x2D3132)); text(g, hot ? L"Aggiorna alla " + v : st == Ag::Controllo ? wstring(L"Controllo\u2026") : st == Ag::Scarico ? L"Scarico " + num(agg.perc) + L"%" : st == Ag::Pronta ? wstring(L"Riavvio\u2026") : wstring(L"Cerca aggiornamenti"), Semi, 17, 898, 124, C(hot ? 0x17191A : CREAM), 0);
      text(g, st == Ag::Aggiornata ? L"Hai l'ultima versione (" + widen(FO_VERSIONE) + L") \u00B7 spimari" : st == Ag::Errore ? e : L"Versione " + widen(FO_VERSIONE) + L" \u00B7 spimari", Med, 13, 1018, 154, C(st == Ag::Errore ? 0xFF7A66 : MUTE), 1); }
    const wchar_t* k[][2] = {{L"W o freccia su", L"Gas"}, {L"S o freccia giù", L"Freno"}, {L"X  e  Z", L"Marcia su e giù"}, {L"V", L"Frizione"}, {L"Spazio", L"Colpo di gas"}, {L"1-9  e  0", L"Gas fisso, 0 lo lascia"}, {L"Frecce lati", L"Cambia motore"},
        {L"E", L"Accendi e spegni"}, {L"A", L"Pilota automatico"}, {L"G", L"Cambio automatico"}, {L"T", L"Controllo di trazione"}, {L"C", L"Cambia microfono"}, {L"R", L"Registra in WAV"}, {L"+  e  -", L"Volume"}, {L"F11", L"Schermo intero"}, {L"F1", L"Questo aiuto"}};
    for (int i = 0; i < 16; ++i) { const F x = i < 8 ? 262 : 660, y = 172 + (i % 8) * 31.f; text(g, k[i][0], Semi, 18, x, y, C(ORANGE)); text(g, k[i][1], Body, 16, x + 130, y, C(CREAM)); }
    const wchar_t* tip[] = {L"Prima volta: attiva il cambio automatico (G) e tieni premuto W.", L"Con il mouse: premi un pedale e trascina su e giù per dosarlo.", L"Partenza da gara: in prima, tieni freno e gas insieme, poi lascia il freno. Quasi tutte le auto e le moto ce l'hanno.",
        L"Controller Xbox: grilletti per gas e freno, RB e LB per le marce, X frizione, Y colpo di gas, Start accensione.", L"Il disegno del motore è rallentato, altrimenti a questi giri non si vedrebbe nulla."};
    for (int i = 0; i < 5; ++i) { disc(g, 266, 448 + i * 28.f, 3, C(ORANGE)); text(g, tip[i], Body, 14, 280, 448 + i * 28.f, C(CREAM)); }
    line(g, 262, 596, 1018, 596, C(LINE)); text(g, L"Simulatore originale: Firing Order di Meenic, licenza MIT. Tutti i suoni sono calcolati dal vivo, senza campioni.", Body, 14, 262, 620, C(MUTE)); text(g, L"Fai clic o premi F1 per chiudere", Med, 16, 262, 650, C(CREAM));
}

struct Surface { HDC dc = nullptr; HBITMAP bm = nullptr; HGDIOBJ old = nullptr; BYTE* px = nullptr; std::unique_ptr<gp::Bitmap> b; int w = 0, h = 0;
    void make(int W, int H) { drop(); BITMAPINFO i{}; i.bmiHeader.biSize = sizeof i.bmiHeader; i.bmiHeader.biWidth = W; i.bmiHeader.biHeight = -H; i.bmiHeader.biPlanes = 1; i.bmiHeader.biBitCount = 32; dc = CreateCompatibleDC(nullptr); bm = CreateDIBSection(dc, &i, DIB_RGB_COLORS, (void**)&px, nullptr, 0); old = SelectObject(dc, bm); b.reset(new gp::Bitmap(W, H, W * 4, PixelFormat32bppPARGB, px)); w = W; h = H; }
    void drop() { if (!dc) return; b.reset(); SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc); dc = nullptr; } };
static Surface base, mid, back;
static void setup(Graphics& g) { g.SetSmoothingMode(gp::SmoothingModeAntiAlias); g.SetTextRenderingHint(gp::TextRenderingHintAntiAlias); g.SetPixelOffsetMode(gp::PixelOffsetModeHalf); g.TranslateTransform(A.ox, A.oy); g.ScaleTransform(A.s, A.s); }
static void paint() {
    if (A.cw < 50 || A.ch < 50) return;
    if (back.w != A.cw || back.h != A.ch || !back.dc) { base.make(A.cw, A.ch); mid.make(A.cw, A.ch); back.make(A.cw, A.ch); A.dirty = true; }
    A.s = std::min(A.cw / DW, A.ch / DH); A.ox = (A.cw - DW * A.s) / 2; A.oy = (A.ch - DH * A.s) / 2;
    if (A.dirty) { Graphics g(base.b.get()); setup(g); drawStatic(g); g.Flush(gp::FlushIntentionSync); }
    // strato intermedio: comandi e liste, rifatto solo quando qualcosa cambia davvero
    static std::vector<int> was; static std::vector<Hit> slowHits; const bool rec = A.wav != nullptr;
    std::vector<int> now{A.hot, A.down, A.cur, A.mode, A.help, A.full, S->autoOn, S->autoGear, S->traction, S->studio.mic, (int)std::lround(S->studio.volume * 200), (int)std::lround(A.latched * 9), rec, rec ? (int)(A.clock * 2) : 0, (int)agg.stato};
    if (A.dirty || now != was) { was = now; memcpy(mid.px, base.px, (size_t)A.cw * A.ch * 4); A.hits.clear(); Graphics g(mid.b.get()); setup(g); header(g); if (A.mode == 0) slowDrive(g); g.Flush(gp::FlushIntentionSync); slowHits = A.hits; }
    A.dirty = false; GdiFlush(); memcpy(back.px, mid.px, (size_t)A.cw * A.ch * 4); A.hits = slowHits;
    { Graphics g(back.b.get()); setup(g); if (A.mode == 0) drawDrive(g); else drawQuiz(g);
      if (A.help) drawHelp(g);
      if (A.clock < A.toastUntil && !A.help) { const F w = textW(g, A.toast, Semi, 18) + 44; RectF r(616 - w / 2, 699, w, 38); box(g, r, 20, C(CREAM)); text(g, A.toast, Semi, 18, 616, 718, C(0x17191A), 0); if (A.toastFolder || agg.stato == Aggiornatore::Disponibile) A.hits.insert(A.hits.begin(), Hit{BToast, r}); }
      g.Flush(gp::FlushIntentionSync); }
    HDC d = GetDC(A.w); BitBlt(d, 0, 0, A.cw, A.ch, back.dc, 0, 0, SRCCOPY); ReleaseDC(A.w, d);
}

// ---------------------------------------------------------------- controller Xbox (facoltativo, caricato se c'e')
struct Pad { WORD b; BYTE lt, rt; SHORT a[4]; }; struct PadState { DWORD n; Pad p; };
static DWORD(WINAPI* padGet)(DWORD, PadState*) = nullptr; static double padGas = 0, padBrake = 0; static bool padClutch = false;
static void pollPad() {
    static double retry = 0; static WORD was = 0; padGas = padBrake = 0; padClutch = false; if (!padGet || A.clock < retry) return;
    PadState s{}; if (padGet(0, &s) != 0) { retry = A.clock + 2; was = 0; return; }
    if (GetForegroundWindow() != A.w) { was = s.p.b; return; }
    padGas = s.p.rt / 255.0; padBrake = s.p.lt / 255.0; if (padGas < 0.05) padGas = 0; if (padBrake < 0.05) padBrake = 0; padClutch = s.p.b & 0x4000;
    const WORD press = s.p.b & ~was; was = s.p.b; if (A.mode || A.help) return;
    if (padGas > 0.1 || padBrake > 0.1) takeOver();
    if (press & 0x0200) gearCmd(1); 
    if (press & 0x0100) gearCmd(-1);
    if (press & 0x8000) { takeOver(); A.blip = 0.22; }
    if (press & 0x0010) act(BIgn);
    if (press & 0x0008) choose(A.cur + 1);
    if (press & 0x0004) choose(A.cur - 1);
}

static void tick() {
    static auto last = std::chrono::steady_clock::now(); const auto now = std::chrono::steady_clock::now(); const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count()); last = now; A.clock += dt; A.blip -= dt;
    pollPad(); const bool drive = A.mode == 0; auto m = [&](int id) { return A.down == id ? A.mPedal : 0.0; };
    S->gas = drive ? std::max({A.kGas ? 1.0 : 0, A.latched, A.blip > 0 ? 0.85 : 0, m(PGas), padGas}) : 0; S->brake = drive ? std::max({A.kBrake ? 0.85 : 0, m(PBrake), padBrake}) : 0; S->clutch = drive ? std::max(A.kClutch || padClutch ? 1.0 : 0, m(PClutch)) : 0;
    if (S->tooFast.exchange(false)) say(L"Troppo veloce per quella marcia: il motore andrebbe fuori giri");
    std::unique_ptr<Engine> dead; int nv, n4;
    { std::lock_guard<std::mutex> l(S->mx); A.t = S->shown; A.trial = S->trial; nv = S->trial.newV; n4 = S->trial.new400; S->trial.newV = S->trial.new400 = 0; for (int i = 0; i < 4096; ++i) A.wave[i] = S->ring[(S->rpos + i) & 4095]; dead = std::move(S->outgoing); }
    dead.reset(); if (A.wav) wavPump(false);
    if (A.trial.clean && drive && S->ready == S->building) { const wstring k = widen(spec().name);
        if (nv && (!A.bestV || A.trial.tV < A.bestV)) { A.bestV = A.trial.tV; iniSet(k.c_str(), L"scatto", A.bestV); say(L"Record 0\u2013" + num(goalKmh(spec())) + L": " + secs(A.bestV)); }
        if (n4 && (!A.best400 || A.trial.t400 < A.best400)) { A.best400 = A.trial.t400; iniSet(k.c_str(), L"m400", A.best400); say(L"Record sui 400 metri: " + secs(A.best400)); } }
    if (A.mode == 1 && A.q.state == 1 && A.t.running) A.q.t += dt;
    const double e = 1 - exp(-dt * 28); A.needle += (A.t.rpm - A.needle) * e; A.needleV += ((spec().propeller ? A.t.rpm * spec().propGear : A.t.kmh) - A.needleV) * e;
    const double before = A.vis; if (A.t.rpm > 20) A.vis += dt * 360 * (0.25 + 2.0 * A.t.rpm / spec().redline); 
    if (spec().flap) { if (A.t.running && std::floor(before / 360) != std::floor(A.vis / 360) && A.puffs.size() < 24) A.puffs.push_back({666, 584 + (double)(A.rng() % 14), 6, 0.9});
        for (auto& p : A.puffs) { p.x += dt * 110; p.y -= dt * 10; p.r += dt * 20; p.a -= dt * 0.55; } A.puffs.erase(std::remove_if(A.puffs.begin(), A.puffs.end(), [](const App::Puff& p) { return p.a <= 0; }), A.puffs.end()); }
    if (A.vis > 1e7) A.vis = std::fmod(A.vis, 2160);
    if (agg.stato == Aggiornatore::Disponibile && !aggAvvisato && A.mode == 0 && !A.help) { aggAvvisato = true; std::lock_guard<std::mutex> l(agg.mx); say(L"È uscita la versione " + agg.versione + L": fai clic qui per aggiornare", false, 14); }
    if (agg.stato == Aggiornatore::Pronta) { static double quando = 0; if (!quando) { quando = A.clock + 0.8; if (A.wav) toggleRec(); } else if (A.clock > quando) { if (Aggiornatore::riavvia()) { DestroyWindow(A.w); return; } agg.err(L"Aggiornato: chiudi e riapri il programma"); } }
    if (S->cpu > 0.9) say(L"Il PC fatica a calcolare il suono in tempo reale: chiudi altri programmi"); 
    const auto p0 = std::chrono::steady_clock::now(); paint(); A.uiCpu += (std::chrono::duration<double>(std::chrono::steady_clock::now() - p0).count() - A.uiCpu) * 0.05;
    if (getenv("FO_DEBUG")) { wchar_t b[80]; swprintf(b, 80, L"%.1f ms, audio %.0f%%", A.uiCpu * 1000, S->cpu * 100); HDC d = GetDC(A.w); TextOutW(d, 200, 4, b, (int)wcslen(b)); ReleaseDC(A.w, d); }
}

// ---------------------------------------------------------------- finestra
static void drag() {
    if (A.down == BVol) S->studio.volume = clampd((A.mx - 850) / 110, 0, 1) * 1.5;
    const RectF* r = A.down == PGas ? &GGas : A.down == PBrake ? &GBra : A.down == PClutch ? &GClu : nullptr; if (r) A.mPedal = clampd((r->GetBottom() - A.my) / (r->Height * 0.85), 0.05, 1);
}
static int under() { for (auto& h : A.hits) if (inside(h.r, A.mx, A.my)) return h.id; return None; }
static void keyDown(WPARAM k, bool rep) {
    if (k == VK_F11 && !rep) return fullscreen();
    if (k == VK_ESCAPE) { if (A.help) A.help = false; else if (A.full) fullscreen(); return; }
    if (k == VK_F1 && !rep) { A.help = !A.help; return; }
    if (k == VK_OEM_PLUS || k == VK_ADD || k == VK_OEM_MINUS || k == VK_SUBTRACT) { S->studio.volume = clampd(S->studio.volume + (k == VK_OEM_PLUS || k == VK_ADD ? 0.1 : -0.1), 0, 1.5); return; }
    if (A.help || rep) return;
    int d = k >= '0' && k <= '9' ? (int)k - '0' : k >= VK_NUMPAD0 && k <= VK_NUMPAD9 ? (int)k - VK_NUMPAD0 : -1;
    if (A.mode == 1) { if (d >= 1 && d <= 4) quizPick(d - 1); else if (k == VK_RETURN || k == VK_SPACE) { if (A.q.state == 2) quizNext(); else if (A.q.state != 1) quizStart(); } return; }
    if (d >= 0) { takeOver(); A.latched = d / 9.0; return; }
    switch (k) {
        case 'W': case VK_UP: takeOver(); A.latched = 0; A.kGas = true; break;
        case 'S': case VK_DOWN: takeOver(); A.latched = 0; A.kBrake = true; break;
        case 'V': takeOver(); A.kClutch = true; break;
        case VK_SPACE: takeOver(); A.blip = 0.22; break;
        case VK_LEFT: choose(A.cur - 1); break;
        case VK_RIGHT: choose(A.cur + 1); break;
        case 'X': gearCmd(1); break;
        case 'Z': gearCmd(-1); break;
        case 'E': act(BIgn); break;
        case 'A': act(BAuto); break;
        case 'G': act(BGear); break;
        case 'T': act(BTrac); break;
        case 'C': S->studio.mic = (S->studio.mic + 1) % 3; break;
        case 'R': act(BRec); break;
    }
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
        case WM_SIZE: A.cw = LOWORD(b); A.ch = HIWORD(b); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(w, nullptr); return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)b)->ptMinTrackSize = {860, 560}; return 0;
        case WM_DPICHANGED: { RECT* r = (RECT*)b; if (!A.full) SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
        case WM_ENTERSIZEMOVE: SetTimer(w, 1, 15, nullptr); return 0;
        case WM_EXITSIZEMOVE: KillTimer(w, 1); return 0;
        case WM_TIMER: tick(); return 0;
        case WM_MOUSEMOVE: A.mx = (GET_X_LPARAM(b) - A.ox) / A.s; A.my = (GET_Y_LPARAM(b) - A.oy) / A.s; A.hot = under(); drag(); return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: A.mx = (GET_X_LPARAM(b) - A.ox) / A.s; A.my = (GET_Y_LPARAM(b) - A.oy) / A.s; A.hot = A.down = under(); SetCapture(w);
            if (A.down == PGas || A.down == PBrake || A.down == PClutch) { takeOver(); A.latched = 0; } drag();
            if (A.down && !(A.down >= PClutch && A.down <= PGas) && A.down != BVol) act(A.down); return 0;
        case WM_LBUTTONUP: case WM_CAPTURECHANGED: A.down = 0; if (m == WM_LBUTTONUP) ReleaseCapture(); return 0;
        case WM_SETCURSOR: if (LOWORD(b) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, A.hot ? (LPCWSTR)IDC_HAND : (LPCWSTR)IDC_ARROW)); return TRUE; } break;
        case WM_KILLFOCUS: A.kGas = A.kBrake = A.kClutch = false; A.down = 0; return 0;
        case WM_SYSKEYDOWN: if (a == VK_F10) return 0; break;
        case WM_KEYDOWN: keyDown(a, (b & (1 << 30)) != 0); return 0;
        case WM_KEYUP: if (a == 'W' || a == VK_UP) A.kGas = false; if (a == 'S' || a == VK_DOWN) A.kBrake = false; if (a == 'V') A.kClutch = false; return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE, LPWSTR arg, int show) {
    Aggiornatore::pulisci();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); ULONG_PTR tok; gp::GdiplusStartupInput in; gp::GdiplusStartup(&tok, &in, nullptr); loadFonts(h);
    PWSTR p = nullptr; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Music, 0, nullptr, &p))) A.folder = wstring(p) + L"\\Firing Order"; CoTaskMemFree(p); p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { wstring d = wstring(p) + L"\\FiringOrder"; CreateDirectoryW(d.c_str(), nullptr); A.ini = d + L"\\record.ini"; } CoTaskMemFree(p);
    for (auto n : {L"xinput1_4.dll", L"xinput9_1_0.dll"}) if (HMODULE x = LoadLibraryW(n)) { padGet = (decltype(padGet))(void*)GetProcAddress(x, "XInputGetState"); if (padGet) break; }
    buildItems(); layoutList(); loadBest(); A.quizBest = (int)iniGet(L"Quiz", L"record");
    S = new Sound; S->begin(item().spec);
    WNDCLASSEXW c{}; c.cbSize = sizeof c; c.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS; c.lpfnWndProc = proc; c.hInstance = h; c.lpszClassName = L"FiringOrderGui"; c.hIcon = c.hIconSm = LoadIconW(h, MAKEINTRESOURCEW(1)); RegisterClassExW(&c);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0); HDC dc = GetDC(nullptr); const double dpi = GetDeviceCaps(dc, LOGPIXELSX) / 96.0; ReleaseDC(nullptr, dc);
    const double k = std::min({dpi * 1.1, (wa.right - wa.left - 30) / (double)DW, (wa.bottom - wa.top - 50 * dpi) / (double)DH}); RECT r{0, 0, (LONG)(DW * k), (LONG)(DH * k)}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE); const int W = r.right - r.left, H = r.bottom - r.top;
    A.w = CreateWindowExW(0, c.lpszClassName, L"Firing Order", WS_OVERLAPPEDWINDOW, wa.left + (wa.right - wa.left - W) / 2, wa.top + (wa.bottom - wa.top - H) / 2, W, H, nullptr, nullptr, h, nullptr);
    BOOL on = TRUE; DwmSetWindowAttribute(A.w, 20, &on, sizeof on); if (iniGet(L"App", L"avviata") == 0) { A.help = true; iniSet(L"App", L"avviata", 1); }
    ShowWindow(A.w, show); if (wcsstr(arg, L"--dopo-aggiornamento")) say(L"Aggiornato alla versione " + widen(FO_VERSIONE), false, 8);
    agg.controlla(); if (!S->live) say(L"Nessuna uscita audio trovata: collega cuffie o casse e riavvia", false, 12);
    timeBeginPeriod(1); auto next = std::chrono::steady_clock::now(); MSG m; bool go = true;
    while (go) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) { go = false; break; } TranslateMessage(&m); DispatchMessageW(&m); }
        if (!go) break;
        if (IsIconic(A.w)) { if (A.wav) wavPump(false); Sleep(40); { std::unique_ptr<Engine> dead; std::lock_guard<std::mutex> l(S->mx); dead = std::move(S->outgoing); } next = std::chrono::steady_clock::now(); continue; }
        tick(); next += std::chrono::microseconds(16667); const auto now = std::chrono::steady_clock::now(); if (next < now) { next = now; Sleep(1); } else std::this_thread::sleep_until(next);
    }
    if (A.wav) wavPump(true);
    S->end(); timeEndPeriod(1); ExitProcess(0);
}
