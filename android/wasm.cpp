// Ponte tra il simulatore originale (non modificato) e l'interfaccia Android.
#define main firing_order_cli_main
#include "../original/firing-order.cpp"
#undef main
#include <emscripten/emscripten.h>
static std::vector<EngineSpec> specs; static std::unique_ptr<Engine> eng; static Studio* st; static AutoDriver drv;
static float out[1024]; static double tel[24]; static double level = 0; static std::string js;
#define API extern "C" EMSCRIPTEN_KEEPALIVE
API const char* fo_init() {
    specs = makeEngines(); st = new Studio; js = "["; char b[400];
    for (auto& s : specs) {
        snprintf(b, sizeof b, "%s{\"key\":\"%s\",\"idle\":%g,\"red\":%g,\"vmax\":%g,\"gears\":%d,\"prop\":%d,\"pg\":%g,\"kind\":%d,\"flap\":%d,\"fire\":[", js.size() > 1 ? "," : "", s.name.c_str(), s.idle, s.redline, s.vmax, s.gears, (int)s.propeller, s.propGear, (int)s.kind, (int)s.flap); js += b;
        for (size_t i = 0; i < s.cyl.size(); ++i) { snprintf(b, sizeof b, "%s%g", i ? "," : "", s.cyl[i].fireDeg); js += b; }
        js += "]}";
    }
    js += "]"; return js.c_str();
}
API void fo_select(int i) { eng = std::make_unique<Engine>(specs[i]); eng->start(); drv.reset(); level = 0; }
API float* fo_out() { return out; }
API double* fo_tel() { return tel; }
API int fo_shift(int d) { return (int)eng->userShift(d); }
API void fo_ignition() { eng->toggleIgnition(); }
API void fo_neutral() { drv.reset(); eng->neutral(); }
API void fo_set(int mic, double vol) { st->mic = mic; st->volume = vol; }
API void fo_render(double gas, double brake, double clutch, int autoGear, int trac, int autoOn, int muted) {
    const int n = 512;
    if (autoOn) drv.drive(*eng, n / (double)RATE);
    else { eng->setThrottle(gas); eng->setBrake(brake); eng->setClutch(clutch); eng->setAutomatic(autoGear); }
    eng->setTraction(trac);
    const double to = muted ? std::max(0.0, level - 0.12) : std::min(1.0, level + 0.12); st->render(*eng, out, n, level, to); level = to;
    const Telemetry t = eng->telemetry(); int k = 0;
    for (double v : {t.rpm, t.throttle, t.brake, 1 - t.clutch, t.map * 1.013, t.kmh, t.kw, t.nm, t.slip, t.g, (double)t.gear, (double)t.running, (double)t.limiter, (double)t.shifting, (double)t.clutchSlip, (double)t.traction, (double)t.launch}) tel[k++] = v;
}
