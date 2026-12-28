// =============================================================================
//  FIRING ORDER  -  a physically based engine sound simulator in pure C++17
//  SPDX-License-Identifier: MIT
// =============================================================================
//
//  There are no audio samples and no third-party libraries in here. Every sound
//  is the by-product of a small engine simulation that runs 96,000 times a second:
//
//    * each cylinder has a real volume, pressure, temperature and gas mass
//    * valves / ports open by crank angle and let gas flow through them
//    * fuel burns over a range of crank angle, which pushes the piston
//    * pressure waves travel along headers, collectors, mufflers and tailpipes,
//      reflect at every joint, and steepen into the "rasp" of a loud exhaust
//    * the crankshaft, clutch, gearbox and car are what set the RPM
//
//  So the V8 burble comes from the firing order, the boxer rumble from unequal
//  headers, and the lumpy idle from exhaust gas diluting the next charge.
//
//  BUILD
//    Linux     g++ -O2 -std=c++17 firing-order.cpp -o firing-order -pthread -ldl
//    macOS     clang++ -O2 -std=c++17 firing-order.cpp -o firing-order -framework AudioToolbox
//    Windows   cl /O2 /std:c++17 /EHsc /utf-8 firing-order.cpp           (Visual Studio)
//              g++ -O2 -std=c++17 firing-order.cpp -o firing-order.exe -static -lwinmm   (MinGW)
//    (always build with optimisation on; a debug build may be too slow for live audio)
//
//  RUN
//    firing-order                              interactive, live sound
//    firing-order --list                       list the engines
//    firing-order --render 3 out.wav 30        render engine 3 to a WAV, 30 seconds
//    firing-order --render-all folder 30       render every engine
//
//    firing-order --test                       check every engine on this computer
//
//  ADD YOUR OWN ENGINE: see makeEngines(), section 5. Loudness is set automatically.
// =============================================================================

// Define FIRING_ORDER_NO_APP to include the simulation in another program: no audio output, screen, keys or main().
// Call flushDenormals() once on its audio thread, or engines that are switched off use 2 to 3 times more CPU.
#ifndef FIRING_ORDER_NO_APP
#if defined(_WIN32)
  #ifndef NOMINMAX
  #define NOMINMAX
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <mmsystem.h>
  #include <xinput.h>
  #ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
    #define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
  #endif
  #ifdef _MSC_VER
    #pragma comment(lib, "winmm.lib")
    #pragma comment(lib, "user32.lib")
  #endif
#else
  #include <dlfcn.h>
  #include <fcntl.h>
  #include <signal.h>
  #include <sys/ioctl.h>
  #include <termios.h>
  #include <unistd.h>
  #if defined(__APPLE__)
    #include <AudioToolbox/AudioToolbox.h>
  #endif
#endif
#endif
#if defined(__SSE2__) || defined(_M_X64)
  #include <xmmintrin.h>
  #define HAS_SSE 1
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// =============================================================================
//  1. CONSTANTS AND SMALL HELPERS
// =============================================================================

constexpr double PI   = 3.14159265358979323846;
constexpr int    RATE = 48000;            // output sample rate
constexpr double SR   = RATE * 2.0;       // simulation rate (2x oversampled)
constexpr double DT   = 1.0 / SR;

constexpr double PATM = 101325.0;         // Pa
constexpr double RGAS = 287.0;            // J/(kg K)
constexpr double GAM  = 1.33;             // heat capacity ratio (hot-gas average)

static double clampd(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }
static double smooth01(double x) { x = clampd(x, 0, 1); return x * x * (3 - 2 * x); }
static double lpCoef(double fc, double sr = SR) { return 1.0 - std::exp(-2 * PI * fc / sr); }

// Very small numbers make CPUs crawl; tell the CPU to round them to zero.
[[maybe_unused]] static void flushDenormals() {
#ifdef HAS_SSE
    _mm_setcsr(_mm_getcsr() | 0x8040);
#endif
}

struct Rng {
    uint32_t s = 0x9E3779B9u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double uni()   { return next() * (1.0 / 4294967296.0); }       // 0..1
    double bi()    { return uni() * 2.0 - 1.0; }                    // -1..1
    double gauss() { return (uni() + uni() + uni() + uni() - 2.0) * 1.732; }
};

struct OnePole {                                                    // 6 dB/oct low-pass
    double a = 1, z = 0;
    void   set(double fc, double sr = SR) { a = lpCoef(fc, sr); }
    double lp(double x) { z += a * (x - z); return z; }
    double hp(double x) { z += a * (x - z); return x - z; }
};

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void bandpass(double f, double q, double sr) {
        double w = 2 * PI * f / sr, al = std::sin(w) / (2 * q), a0 = 1 + al;
        b0 = al / a0; b1 = 0; b2 = -b0; a1 = -2 * std::cos(w) / a0; a2 = (1 - al) / a0;
    }
    void lowpass(double f, double q, double sr) {
        double w = 2 * PI * f / sr, al = std::sin(w) / (2 * q), a0 = 1 + al, c = std::cos(w);
        b1 = (1 - c) / a0; b0 = b2 = b1 / 2; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double run(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct Delay {
    std::vector<float> buf;
    size_t mask = 0, w = 0;
    void init(double maxSamples) {
        size_t n = 16;
        while (n < static_cast<size_t>(maxSamples) + 8) n <<= 1;
        buf.assign(n, 0.0f); mask = n - 1; w = 0;
    }
    void write(double x) { buf[w & mask] = static_cast<float>(x); ++w; }
    double read(double d) const {                                   // d >= 1
        size_t i = static_cast<size_t>(d);
        double f = d - static_cast<double>(i);
        return buf[(w - i) & mask] * (1 - f) + buf[(w - i - 1) & mask] * f;
    }
};

// =============================================================================
//  2. PIPES: one-dimensional pressure waves running in both directions
// =============================================================================

struct Pipe {
    Delay fwd, bwd;                 // fwd runs away from the engine, bwd runs back
    OnePole lossF, lossB;           // wall friction eats the high frequencies
    double D = 10;                  // travel time in samples
    double S = 1e-3, Z = 1, Y = 1;  // area, impedance, admittance
    double g = 1;                   // broadband loss
    double steep = 0, shF = 0;      // wave steepening (loud peaks travel faster)
    double outF = 0, outB = 0;      // what arrives at the far end / the engine end

    void init(double len, double area, double c, double rho, double lossHz, double gain, double steepness) {
        S = area; Z = rho * c / S; Y = 1 / Z;
        D = std::max(3.0, len / c * SR);
        fwd.init(D * 1.5 + 8); bwd.init(D * 1.5 + 8);
        lossF.set(lossHz); lossB.set(lossHz);
        g = gain; steep = steepness;
    }
    void arrive(double speed, double rasp = 1) {     // speed: relative speed of sound (hot gas is faster)
        // Finite-amplitude waves: crests catch up with troughs and form shock fronts.
        double k = clampd(outF * 8.9e-6 * steep * rasp, -0.14, 0.14);
        shF += 0.25 * (k - shF);
        receive(speed, shF);
    }
    void receive(double speed, double shift) {
        const double d = D / speed;
        outF = lossF.lp(fwd.read(std::max(1.0, d * (1 - shift)))) * g;
        outB = lossB.lp(bwd.read(std::max(1.0, d))) * g;
    }
    void send(double inF, double inB) { fwd.write(inF); bwd.write(inB); }
};

// Gas flow through a valve between a volume (cylinder) and the end of a pipe.
// Solved implicitly, so it stays stable no matter how far the valve is open.
// Returns mass flow out of the volume in kg/s; Upipe is the flow entering the pipe.
static inline double valveFlow(double Pc, double Tc, double V, double Pp, double Tp,
                               double Z, double A, double& Upipe) {
    if (Pp < 0.1 * PATM) Pp = 0.1 * PATM;
    const double d    = Pc - Pp;
    const bool   out  = d >= 0;
    const double Pu   = out ? Pc : Pp, Pd = out ? Pp : Pc, Tu = out ? Tc : Tp;
    const double rho  = Pu / (RGAS * Tu);
    // Volume change on the way through: the gas expands, and takes on the pipe's temperature.
    const double rat  = std::min(6.0, Pu / Pd) * (out ? Tp / Tc : 1.0);
    const double comp = GAM * Pc * DT / V;
    const double Zt   = out ? Z * rat + comp : Z + comp * rat;
    const double k    = 2 * A * A / rho;
    double U = 0.5 * (-k * Zt + std::sqrt(k * k * Zt * Zt + 4 * k * std::fabs(d)));
    U = std::min(U, 0.67 * A * std::sqrt(RGAS * Tu));               // choked at sonic speed
    if (!out) {                                                     // density at the actual port pressure
        Upipe = -U;
        return -U * std::max(0.1 * PATM, Pp - Z * U) / (RGAS * Tp);
    }
    Upipe = U * rat;
    return U * rho;
}

// =============================================================================
//  3. ENGINE DESCRIPTION
// =============================================================================

enum class Kind  { FourStroke, TwoStroke, Rotary };
enum class Blown { None, Turbo, Roots };
enum class Valve { None, BlowOff, Flutter };

struct CylSpec  { double fireDeg; int bank; double headerLen; int header; }; // header -1 = its own
struct PipeSpec { double len, dia, lossHz, gain; };                          // metres, metres, Hz, 0..1

struct EngineSpec {
    std::string name, blurb;
    Kind   kind = Kind::FourStroke;
    bool   diesel = false;
    bool   reductionStart = false;               // geared starter motor, on a two-stroke a kick start
    double startLoud = 2.5;                      // loudness of the starter
    double startClatter = 0;                     // a big twin's starter rattles at every compression
    double starterGear = 1;                      // whine of its reduction gear
    double starterDecay = 0;                     // how fast its sound fades after release, per second
    bool   fadeCrank = false;                    // its sound fades as the engine nears idle
    bool   spragStart = false;                   // permanently meshed bike starter
    double caseLevel = 1;                        // shaking of the engine while it catches
    double coldTurns = 0;                        // crank turns before a cold engine may fire, 0 = by size
    double startOpen = 0;                        // 1 = barks as soon as it fires, 0 = muffled for a moment
    double startBypass = 0;                      // exhaust valve past the muffler, open for the first seconds
    double bypassRev = 0;                        // share of it left when you rev
    double bypassHold = 2, bypassClose = 0;      // seconds until it closes, how slowly; 0 = plain fade
    double startHiss = 1;                        // hiss of the intake and tailpipe while it catches
    double startFast = 500, startFlare = 0.20;   // extra rpm when cold, flare in multiples of idle
    bool   pumpInjector = false;                 // the camshaft drives the injectors, so they knock
    std::vector<CylSpec> cyl;

    double litres = 2, boreStroke = 1.0, compression = 10.5, rodRatio = 1.7;
    double idle = 850, redline = 6500, inertia = 0.12;
    double breath = 1.0;                         // valve area multiplier
    double evo = 128, evc = 374, ivo = 346, ivc = 588;   // valve timing, deg after firing TDC
    double walls = 1.0;                          // heat lost to the cylinder walls
    double friction = 1.0;
    double burnVar = 0.03;                       // how much each combustion differs
    double topVar = 1;                           // random strength and timing at high revs, 1 = same as at idle
    double burnDur = 52;
    bool   flap = false;                         // the sound comes from a loose flap, see flapSound()

    double headerDia = 0.042;
    std::vector<PipeSpec> exhaust;               // per bank, collector to tip
    int    crossAfter = -1;                      // X-pipe after this exhaust section
    double crossMix = 0;
    double steep = 1.0, topRasp = 1;             // exhaust rasp, share of it left near the redline
    double exNoise = 1.0, idleHiss = 1.0;        // turbulence hiss
    double intakeHiss = 1.0, turboHiss = 1.0;    // the same at the air inlet and in the compressor
    double idleEdge = 0;                         // extra upper harmonics at idle
    double airHz = 11000;                        // distance to the listener dulls the exhaust
    double stackSpacing = 0;                     // projected spacing of individual exhaust outlets, metres
    double deep = 1;                             // lowest notes at the tailpipe, less from a small one
    double puffs = 1;                            // at low load the hiss comes in puffs, 0 = steady
    double chatter = 0;                          // steady rattle of a bare engine and its chain

    double runnerLen = 0.32, plenum = 3.0;       // metres, litres
    double ductLen = 0.45;
    double runnerLoss = 0;                       // speed pressure lost by air leaving a runner, 1 = all of it

    Blown  blown = Blown::None;
    double boostBar = 0, spool = 1.0, whistle = 1.0;
    Valve  bov = Valve::None;

    bool   plain = false;                        // the plain mix: steady hiss and wind, no extra knock or variation
    double bare = 0;                             // 1 = open headers: full gas lets all the hiss and wind through
    double crackle = 0.0;                        // pops on the overrun, 0..1
    double brakeCrackle = 1;                     // share of it left when braking
    double catalyst = 0.0;                       // catalytic converters burn up stray fuel before it can pop, 0..1
    double exLevel = 1, inLevel = 0.35, mechLevel = 0.18, gearWhine = 0;
    double dryClutch = 0;                        // rattle of a dry clutch's loose plates, 0..1
    std::array<double, 3> block{{850, 1900, 3600}};      // structure resonances, Hz

    double mass = 1400, vmax = 260;              // vehicle
    int    gears = 6;
    double spread = 4.2, shiftTime = 0.22;       // first-to-top ratio spread; under 0.1 s = quick-shift
    double grip = 0.9;                           // tyre grip through the driven wheels, in g
    double squeal = 1.0;                         // tyre noise (0 on dirt)
    double pedalTime = 0.20;                     // seconds for the foot to push the gas right down
    bool   propeller = false;                    // propeller load instead of a car
    double propGear = 1.0; int propBlades = 3; double propLevel = 0.5;
};

// =============================================================================
//  4. THE ENGINE SIMULATION
// =============================================================================

struct Telemetry {
    double rpm = 0, throttle = 0, pedal = 0, brake = 0, clutch = 1, map = 1, boost = 0, kmh = 0, kw = 0, nm = 0, slip = 0, g = 0;
    int  gear = 0;
    bool running = false, starting = false, limiter = false, shifting = false, clutchSlip = false, traction = false, launch = false;
    bool automatic = false, tcOn = true;
};

class Engine {
public:
    EngineSpec spec;

    // Engines with another seed differ a little, like two cars of the same model.
    explicit Engine(const EngineSpec& s, bool calibrate = true, uint32_t seed = 0) : spec(s) {
        for (Rng* r : {&rng, &camNoise, &grit, &plates, &airRng}) r->s *= 2 * seed + 1;    // odd, so never 0
        build();
        if (calibrate) calibrateLevels();
    }

    // ---- controls ------------------------------------------------------------
    // The pedals are targets: a foot needs a moment to travel, see pedals().
    void setThrottle(double t) { gasTarget = clampd(t, 0, 1); }
    void setBrake(double b)    { brakeTarget = clampd(b, 0, 1); }
    void setClutch(double c)   { clutchTarget = clampd(c, 0, 1); }              // 1 = pedal pushed down
    void setAutomatic(bool on) { automatic = on && !spec.propeller; }
    void setTraction(bool on)  { tcOn = on; }
    void setStall(bool on)     { stallMode = on; }
    void toggleIgnition()      { if (ignition) { ignition = false; starter = 0; } else start(); }
    void setCold(double c)     { cold = c; }                                    // 0 = warmed up, 1 = stood overnight
    void coldStart()           { neutral(); ignition = false; starter = 0; coolT = 0.4; }    // stops first, see warmUp()
    void start()               { ignition = true; starter = 5.0; startT = kickT = coolT = 0;
                                 if (spec.reductionStart) {
                                     if (rpm() > spec.idle * (0.85 + lightHold())) { starter = catchT = 0; startT = -1; return; }     // still turning, picks up by itself
                                     drive.engage(spec, cold); catchT = 1;
                                     if (motor.kick) { boot.engage(spec); catchT = (cold > 0.5 ? KICK : 0) + 0.13; }      // cold: the second kick does it
                                     return;
                                 }
                                 catchT = 0.35 + motor.wait * cold + 0.30 * grit.uni(); }
    bool startSounds() const   { return spec.reductionStart && starter > 0; }
    double lightHold() const   { return std::max(0.25 + 0.10 * drive.compact, 0.010 / spec.inertia); }   // light engines need the starter longer
    void warmStart()           { ignition = true; catchT = cold = 0; omega = spec.idle * 2 * PI / 60; }

    // For another program that has its own car: speed, gas and spark cut stay as set until the next call.
    // Glide: seconds to reach the new speed. The time between two calls or a bit more hides the steps between them.
    void hold(double rpm, double gas, bool cut = false, bool on = true, double glide = 0) {
        holdRpm = true; ignition = on; limiting = cut;
        holdOmega = std::max(0.0, rpm) * 2 * PI / 60; glideT = glide;
        if (glide <= 0) omega = holdOmega;
        gasTarget = pedal = clampd(gas, 0, 1);
    }
    void release()                  { holdRpm = false; }                 // back to finding its own speed
    void click(double strength = 9) { clunk = strength; }                // the sound of a gear going in
    void setFiring(int cylinder, bool on) { cyls.at(cylinder).fires = on; }   // off = misfires, still pumps air; from 0, as in spec.cyl

    enum class Shift { Ok, AtEnd, TooFast };
    Shift shift(int dir) {
        if (spec.propeller) return Shift::AtEnd;
        const int from = shifting ? shiftTo : gear;
        int to = std::max(0, std::min(spec.gears, from + dir));
        if (to == from) return Shift::AtEnd;
        // From neutral while rolling, pick the gear that suits the speed.
        if (from == 0) while (to < spec.gears && gearRpm(to) > spec.redline * 0.85) ++to;
        if (dir < 0 && to > 0 && gearRpm(to) > spec.redline * 1.02) return Shift::TooFast;   // would over-rev
        if (shifting && swapped) { queued = dir; return Shift::Ok; }                       // finish this one first
        if (shifting) { shiftTo = to; return Shift::Ok; }
        beginShift(to);
        return Shift::Ok;
    }
    Shift userShift(int dir) { userHold = 2.5; return shift(dir); }     // the automatic leaves the driver's choice alone for a bit
    void neutral() { if (gear || shifting) { queued = 0; beginShift(0); } }
    double gearRpm(int g) const { return wheel * ratio(g) * 60 / (2 * PI); }              // rpm the wheels would ask for

    Telemetry telemetry() const {
        Telemetry t;
        t.rpm = rpm(); t.throttle = thr; t.pedal = pedal; t.brake = brake; t.clutch = 1 - clutchPedal;
        t.map = pPlenum / PATM; t.boost = boost / 1e5;
        t.kmh = vel * 3.6; t.nm = showT; t.kw = std::max(0.0, showT * omega / 1000);
        t.gear = shifting && swapped ? shiftTo : gear;
        t.starting = ignition && (starter > 0 || rpm() < spec.idle * 0.35);
        t.running = ignition && !t.starting; t.limiter = limiting;
        t.shifting = shifting; t.clutchSlip = gear > 0 && !shifting && !locked && pedal > 0.03 && ignition;
        t.slip = slip; t.g = accel / 9.81; t.traction = tcCut > 0.08; t.launch = launchHold; t.automatic = automatic; t.tcOn = tcOn;
        return t;
    }
    double rpm() const { return omega * 60 / (2 * PI); }

    // Stereo wind at the output rate. The two ears share the low frequencies.
    void airflow(int mic, double& left, double& right) {
        if (vel <= 0 || still <= 0) { left = right = 0; return; }
        const double slow = 440 * drift[1].lp(drift[0].lp(airRng.bi()));
        const double fast = 175 * buffet[1].lp(buffet[0].lp(airRng.bi()));
        const double gust = clampd(1 + 0.087 * slow + 0.032 * fast, 0.55, 1.55);
        const double speed = vel * (3.6 / 130);     // 1 at 130 km/h
        const double v = speed * (0.7 + 0.3 * gust);
        const double level = 0.174 * still * gust * v * v * (2 * v / (1 + v * v));
        const double tone = (mic == 2 ? 0.74 : mic == 1 ? 0.94 : 1.32) * (0.55 + 0.45 * v);
        const double core = airRng.bi();
        auto ear = [&](Air& a) {
            const double side = airRng.bi();
            const double motion = clampd(1 + 34 * a.sway.lp(airRng.bi()), 0.55, 1.55);
            const double x = core + a.split.hp(side - core);
            a.roof.a = (2 * PI / RATE) * 125 * tone;
            a.glass.a = (2 * PI / RATE) * 410 * tone;
            const double pressure = a.glass.lp(a.roof.lp(a.cut.hp(x)));
            const double ripple = a.edge2.lp(a.edge1.lp(a.high.hp(side)));
            return pressure + 0.10 * (mic == 2 ? 0.45 : 1) * tone * motion * ripple;
        };
        const double g = level * (mic == 2 ? 1.07 : mic == 1 ? 0.42 : 0.80);
        left = g * ear(flow[0]); right = g * ear(flow[1]);
    }

    double hissDelta[3]{};      // microphone correction: exhaust L/R and intake
    double hissBlend = 0;
    double road = 0;             // tyres and wind, a fifth microphone signal written by step()
    double wind = 0;             // wind in road, used for the recorder's level detector
    bool   inCabin = false;      // set by the microphone: inside a car the hiss stays steady at any load

    // One simulation step. Fills the exhaust (stereo), intake and mechanical signals.
    void step(double& exL, double& exR, double& in, double& mech) {
        pedals();
        gearbox();
        controls();
        const double dTheta = omega * DT;                               // crank radians this step
        thetaDeg += dTheta * (180 / PI);
        if (thetaDeg >= cycle) thetaDeg -= cycle;

        const double gasSpeed = 0.86 + 0.18 * heat;
        const double rasp = 1 - (1 - spec.topRasp) * smooth01((rpm() / spec.redline - 0.86) / 0.08);
        for (auto& h : headers) { h.pipe.arrive(gasSpeed, rasp); h.U = 0; }
        for (auto& b : banks) for (auto& p : b.pipes) p.arrive(gasSpeed, rasp);
        if (shapeHiss()) advanceHiss(gasSpeed);

        double torque = 0, knock = 0, runnerFlow = 0;
        for (auto& c : cyls) {
            if (spec.kind == Kind::TwoStroke) stepTwoStroke(c, dTheta, torque, knock, runnerFlow);
            else                              stepFourStroke(c, dTheta, torque, knock, runnerFlow);
        }

        if (spec.pumpInjector) running += ((starter > 0 || catchT > 0 ? 0.0 : 1.0) - running) * DT * 24;
        stepIntake(runnerFlow, in);
        stepExhaust(exL, exR);
        if (spec.flap) exL = exR = flapSound();
        stepCrank(torque);
        stepMechanical(knock, mech);
        road = roadSound();

        const bool closing = spec.bypassClose > 0;
        if (closing) growl = startT >= 0 && startT < spec.bypassHold ? 1 : growl > 0.002 ? growl * (1 - DT / spec.bypassClose) : 0;
        if (spec.startBypass > 0 && (startT >= 0 || growl > 0)) {            // the first burns skip the muffler
            const double t = startT >= 0 ? startT : 5;
            const double open = 95 * spec.startBypass * smooth01(t / 0.02) * (0.05 + 0.95 * std::exp(-t / 0.13))
                              * (closing ? growl : 1 - smooth01((t - 2) / 3)) * (1 - smooth01(thrLP / 0.25) * (1 - spec.bypassRev));
            for (auto& b : banks) {
                double x = open * b.skip.run(b.skipHp.hp(b.pipes[0].outF));
                if (closing) { b.dull.a = growl >= 1 ? 1 : 0.02 + 0.3 * growl * growl; x = b.dull.lp(x); }     // the bright part goes first
                exL += x * b.panL; exR += x * b.panR;
            }
        }
        if (spec.reductionStart && startT >= 0) {
            const double pickup = (1 - smooth01((startT - 0.35) / 1.4)) * (1 - smooth01(thrLP / 0.25));
            const double cut = spec.cyl.size() >= 8 ? 0 : spec.cyl.size() <= 4 ? 0.60 : 0.90;
            const double flow = 1 - cut * (1 - spec.startOpen) * pickup;
            const double dry = motor.kick && !boot.fired ? 0.008 : 1;          // no fire yet, only air
            puffing += (dry - puffing) * DT * (dry < puffing ? 1000 : 150);
            exL *= flow; exR *= flow; in *= flow;
            for (int i = 0; i < 2; ++i) hissDelta[i] *= flow * (motor.kick ? puffing : 1);
            if (motor.kick) { exL *= puffing; exR *= puffing; in *= puffing; }
            const double shake = motor.kick ? 0 : spec.caseLevel * drive.caseSound(torque, pickup, grit);
            mech += shake; cranked += shake;
        }
        else breath += catchT > 0 && cranking() ? (1 - breath) * DT * 5 : -breath * DT * 60;      // huffing through the pipes before it fires
        road += (inCabin ? 0.5 : 1.8) * cranked;                        // the starter reaches you past the car, too
        exL *= 1 + 1.5 * breath; exR *= 1 + 1.5 * breath;
        for (int i = 0; i < 2; ++i) hissDelta[i] *= 1 + 1.5 * breath;
        hush += ((overrun && !plain ? 0.3 : 1) - hush) * DT * (thrLP > 0.05 ? 30 : 2);       // an engine coasting with the gas shut is quiet
        exL *= hush * gEx * spec.exLevel; exR *= hush * gEx * spec.exLevel;
        in = in * gIn * spec.inLevel + blowerSound();
        if (spec.propeller) { double p = propSound(); exL += p; exR += p; }
        // Switched off and stopped: leftover pressure waves and the wind of a rolling car fade out.
        still = clampd(still + DT * (ignition || omega > 1 ? 10 : -1), 0, 1);
        exL *= still; exR *= still; in *= still; mech *= still; road *= still; wind *= still;
        for (int i = 0; i < 2; ++i) hissDelta[i] *= -hush * gEx * spec.exLevel * still;
        hissDelta[2] *= still;
    }

private:
    struct Cylinder {
        CylSpec s{};
        int header = 0;
        double V = 0, P = PATM, T = 400, m = 0, mf = 0;   // volume, pressure, temp, mass, fresh mass
        double back = 0;                                   // burnt gas pushed back into the intake
        double Q = 0, xb = 0, burnStart = 0, burnDur = 50; // heat release
        double premixed = 0, flash = 5;                    // diesel: share that burns at once, and over how many degrees
        bool   armed = true, burning = false, fires = true;
        double Ux = 0;                                     // last exhaust flow
        double trim = 1;                                   // each cylinder is a little different
        double Pcc = PATM;                                 // crankcase pressure (two-stroke)
        double lastPh = 0;
        Pipe   runner;
    };
    struct Header { Pipe pipe; int bank = 0; double U = 0, Ulast = 0; };
    struct Pulse {
        OnePole fast, slow;
        Pulse() { fast.set(1050); slow.set(27); }
        double relative(double x, double floor, double peak) {
            const double level = fast.lp(x);
            return clampd(level / (slow.lp(level) + floor), 0, peak);
        }
    };
    struct Bank {
        std::vector<Pipe> pipes;
        std::vector<int>  heads;
        OnePole tip, edge, n1, n2, air, skipHp, dull; Biquad skip;
        double flow = 0, fuel = 0, popEnv = 0, popTail = 0, popAmp = 0, popRise = 0, popTau = 0.002, panL = 0.7, panR = 0.7;
        double pj = 0, fIn = 0;
        Pulse pulse;
        Delay travel, path;
        double flight = 0;
        OnePole swirl;
        double distance = 0, tipDelta = 0;
    };

    std::vector<Cylinder> cyls;
    std::vector<Header>   headers;
    std::vector<Bank>     banks;
    Pipe duct;
    OnePole ductTip, inNoise;

    // These pipes carry sound only. The original pressures still drive the cylinders.
    std::vector<Header> hissHeaders;
    std::vector<Bank> hissBanks;
    Pipe quietDuct;
    OnePole quietTip, hissLoss, hissTip;
    Delay inletDelay;
    Pulse inletPulse;
    double suction = 0, hissDepth = 0;
    bool shapeHiss() const { return !plain && !muteExtras; }

    Rng rng;
    Rng airRng{0xb5438f91u};
    struct Air { OnePole split, cut, roof, glass, high, edge1, edge2, sway; } flow[2];
    OnePole drift[2], buffet[2];
    Rng camNoise{0x94ac3721u}, grit, plates{0x5bd1e995u};
    double cam = 0, seat = 0;                     // injector knock: cam load, needle closing
    Biquad head, needle;

    double growl = 0;                         // how far the start bypass is still open
    double puffing = 1;                       // kick start: near silent until it fires
    double cycle = 720, norm = 1;             // shaft degrees per cycle; scale to 4-stroke degrees
    double Vd = 0, Vc = 0, crankR = 0, rodL = 0, pistonA = 0;
    double Aex = 0, Ain = 0, Athr = 0, Vpl = 0;

    double omega = 0, thetaDeg = 0;
    double pedal = 0, thr = 0, thrLP = 0, idleTrim = 0.02, idleAir = 0, idleSpark = 1, rateLP = 0, lastRpm = 0, brake = 0;
    double gasTarget = 0, brakeTarget = 0, clutchTarget = 0, clutchPedal = 0, want = 0, alpha = 0, lastOmega = 0;
    double pPlenum = PATM, boost = 0, turbo = 0, exFlow = 0, exFlowRef = 1, throttleFlow = 0;
    bool   plain = spec.flap || spec.plain;
    double loose = spec.plain ? 1 : 0;                             // how much of spec.bare is heard now
    double running = 0;                           // pump injectors: silent (0) while cranking, else 1
    double ease = 1;                              // ease: 0 lets a diesel knock and hiss in full, see stepExhaust()
    double fresh = 0;                             // 1 = the plain mix while cranking, gone 1.5 s after the engine runs
    double still = 1;                             // 0 once the engine is off and has stopped
    double air = 1, hush = 1, warm = 1, calm = 0.2, rush = 0, rushRef = 1, exDull = 1, exBright = 1, inDull = 1, inBright = 1;     // flow noise, see stepExhaust()
    double heat = 0.4, torqueLP = 0, peakTorque = 100, dragK = 0;
    bool   ignition = false;
    bool   firstFuel = false;
    double plate = 1;                             // eases the throttle open after a restart, 0 while switched off
    double cold = 1, startT = -1, catching = 1, goal = 1;              // see warmUp()
    double catchT = 0, starter = 0, kickT = 0, coolT = 0, coasting = 0, fuelCut = 0, limitHold = 0;
    bool   settling = false;                      // from cranking until the revs are down or the gas is touched
    bool   limiting = false, overrun = false, cutSpark = false;
    bool   holdRpm = false;
    double holdOmega = 0, glideT = 0;             // where hold() is heading, and the seconds left to get there
    // gearbox and clutch
    int    gear = 0, shiftFrom = 0, shiftTo = 0, queued = 0;
    bool   shifting = false, swapped = false, quick = false, locked = false, automatic = false, launchHold = false, stallMode = false;
    double shiftT = 0, bite = 1, twist = 0, shaftT = 0, autoWait = 0, userHold = 0, matchedT = 0, flatT = 0, launchAssist = 0;
    // car
    double vel = 0, accel = 0, wheel = 0, slip = 0, tyreF = 0, gTop = 1, tcCut = 0, tcHeld = 0, showT = 0;
    bool   tcOn = true;
    double bovPhase = 0, bovT = 0, bovAmp = 0, lastThr = 0;
    double phTurbo = 0, phBlower = 0, phGear = 0, phTooth = 0, phProp = 0;
    OnePole bovLp, bovHp, propLp, propHp, whLp, roadLp, windLp, windHp, scrubLp;
    Biquad sq1, sq2;
    double sqEnv = 0, clunk = 0;
    double wob = 0;

    // loose flap
    double push = 0, gut = 0, tank = 1, flapX = -1, flapV = 0, flowWas = 0, leak = 0, grip = 1;
    OnePole sway, soft, wet;
    Biquad cheeks;

    Biquad res[3], cog[3];
    double cranked = 0, grind = 0, pullAvg = 8, tooth = 0, thud = 0, breath = 0; OnePole cogLp;     // see starterSound()
    Rng chain{0x5bd1e995u}; double link = 0; Biquad links[2];
    double clink = 0; Biquad basket[3];           // see clutchRattle()
    double tick = 0, ringing = 0; OnePole tickLp, knockHp, mechLp, ringLp1, ringLp2;

    double gEx = 1, gIn = 1, gMech = 1;

    // ---- construction --------------------------------------------------------
    void build() {
        const int n = static_cast<int>(spec.cyl.size());
        cycle = spec.kind == Kind::Rotary ? 1080 : (spec.kind == Kind::TwoStroke ? 360 : 720);
        norm  = spec.kind == Kind::Rotary ? 720.0 / 1080.0 : 1.0;
        Vd = spec.litres * 1e-3 / n;
        if (spec.kind == Kind::Rotary) Vd = spec.litres * 1e-3 / (n / 3.0);     // three faces per rotor
        Vc = Vd / (spec.compression - 1);
        const double bore = std::cbrt(4 * Vd * spec.boreStroke / PI);
        pistonA = PI * bore * bore / 4;
        crankR = Vd / pistonA / 2;
        rodL = crankR * 2 * spec.rodRatio;
        Aex = 0.120 * pistonA * spec.breath;
        Ain = 0.155 * pistonA * spec.breath;
        const int breathers = spec.kind == Kind::Rotary ? n / 3 : n;
        // Few cylinders share a throttle poorly (their intake strokes do not overlap), so it must be larger.
        Athr = 0.085 * pistonA * breathers * spec.breath * std::pow(std::max(1.0, 4.0 / breathers), 0.7);
        if (spec.kind == Kind::TwoStroke) Athr *= 1.4;
        Vpl = spec.plenum * 1e-3;

        const double cEx = 575, rhoEx = 0.40, cIn = 345, rhoIn = 1.19;

        int nb = 0;
        for (auto& c : spec.cyl) nb = std::max(nb, c.bank + 1);
        banks.resize(nb);
        const double Sh = PI * spec.headerDia * spec.headerDia / 4;

        cyls.resize(n);
        for (int i = 0; i < n; ++i) {
            Cylinder& c = cyls[i];
            c.s = spec.cyl[i];
            c.trim = 1 + 0.012 * rng.bi();
            c.V = volume((cycle - c.s.fireDeg) * norm); c.m = PATM * c.V / (RGAS * 400);   // where the first step finds it
            const double Sr = 0.28 * pistonA * spec.breath;
            c.runner.init(spec.runnerLen * (1 + 0.008 * rng.bi()), Sr, cIn, rhoIn, 6500, 1.0, 0);   // no broadband loss: it would act as an air leak
            int h = c.s.header;
            if (h < 0) h = static_cast<int>(headers.size());
            if (h >= static_cast<int>(headers.size())) {
                headers.resize(h + 1);
                headers[h].bank = c.s.bank;
                headers[h].pipe.init(c.s.headerLen * (1 + 0.004 * rng.bi()), Sh, cEx * 1.06, rhoEx, 14000, 0.985, spec.steep);
                banks[c.s.bank].heads.push_back(h);
            }
            c.header = h;
        }
        for (int b = 0; b < nb; ++b) {
            Bank& bk = banks[b];
            for (auto& p : spec.exhaust) {
                bk.pipes.emplace_back();
                // small left/right length differences keep the two tips from sounding cloned
                bk.pipes.back().init(p.len * (1 + 0.035 * b / std::max(1, nb)), PI * p.dia * p.dia / 4,
                                     cEx * 0.95, rhoEx, p.lossHz, p.gain, spec.steep);
            }
            const double rTip = spec.exhaust.back().dia / 2;
            bk.tip.set(clampd(0.18 * cEx / rTip, 800, 9000)); bk.edge.set(1400); bk.skipHp.set(750); bk.skip.bandpass(750, 1.5, SR);
            bk.n2.set(260); bk.air.set(spec.airHz);
            if (spec.stackSpacing > 0) {
                bk.flight = 1 + b * spec.stackSpacing * SR / 343;
                bk.path.init(bk.flight);
            }
            const double pan = nb == 1 ? 0 : (2.0 * b / (nb - 1) - 1) * 0.55;
            bk.panL = std::cos((pan + 1) * PI / 4); bk.panR = std::sin((pan + 1) * PI / 4);
        }

        duct.init(spec.ductLen, Athr * 1.7, cIn, rhoIn, 7000, 0.97, 0);
        ductTip.set(clampd(0.18 * cIn / std::sqrt(Athr * 1.7 / PI), 500, 6000));
        if (!plain) {
            quietDuct = duct; quietTip = ductTip;
            inletDelay.init(duct.D * 2);
            hissLoss = duct.lossF; hissTip = ductTip;
            hissHeaders = headers; hissBanks = banks;
            for (auto& b : banks) {
                for (const auto& p : b.pipes) b.distance += p.D;
                b.travel.init(b.distance * 1.5);
                b.swirl.set(1600);
            }
        }
        exDull = inDull = lpCoef(1200); exBright = lpCoef(3200); inBright = lpCoef(3500);

        for (int i = 0; i < 3; ++i) res[i].bandpass(spec.block[i], i == 0 ? 2.2 : 3.0, SR);
        if (spec.pumpInjector) { head.bandpass(690, 1.1, SR); needle.bandpass(2150, 1.4, SR); }
        grit.s ^= static_cast<uint32_t>(spec.redline * 977 + spec.litres * 1e5);       // no two starters share their noise
        motor = pickStarter();
        basket[0].bandpass(1450, 9, SR); basket[1].bandpass(2350, 12, SR); basket[2].bandpass(3600, 14, SR);
        const double mp = motor.pitch;
        cog[0].bandpass(620 * mp, 0.9, SR); cog[1].bandpass(1350 * mp, 0.8, SR); cog[2].bandpass(2800 * mp, 0.8, SR); cogLp.set(2200 * mp);
        links[0].bandpass(1.4 * spec.block[0], 1.2, SR); links[1].bandpass(1.2 * spec.block[1], 1.2, SR);
        tickLp.set(5500); knockHp.set(700); mechLp.set(9000); ringLp1.set(1000); ringLp2.set(1000);
        kOpen = lpCoef(25); kClose = lpCoef(spec.shiftTime < 0.1 ? 18 : 11);
        bovLp.set(5200); bovHp.set(900); propLp.set(700); propHp.set(60); whLp.set(9000);
        for (auto& f : drift) f.set(0.48, RATE);
        for (auto& f : buffet) f.set(3, RATE);
        for (auto& a : flow) {
            a.split.set(490, RATE); a.cut.set(38, RATE); a.sway.set(1.6, RATE);
            a.high.set(350, RATE); a.edge1.set(710, RATE); a.edge2.set(1500, RATE);
        }
        roadLp.set(260); windLp.set(900); windHp.set(250); scrubLp.set(2600);
        sway.set(2.5); soft.set(2600); wet.set(3500); cheeks.bandpass(250, 1.1, SR);
        sq1.bandpass(815, 14, SR); sq2.bandpass(1240, 11, SR);

        const double perCycle = spec.kind == Kind::TwoStroke ? 2 : 1;
        const double shown = spec.litres * (spec.kind == Kind::Rotary ? 2 : 1);
        peakTorque = 95 * shown * (spec.flap ? 2 : 1) * (1 + 0.8 * spec.boostBar);     // a two-stroke fires twice as often, but weaker
        exFlowRef = shown * 1e-3 * perCycle * 1.1 * spec.redline / 120 * 0.42;
        rushRef = exFlowRef / 0.42 * 0.7 * (1 + spec.boostBar);
        calm = plain ? 1 : 0.20;
        gTop = spec.redline * 2 * PI / 60 / (spec.vmax / 3.6);
    }

    // Run on a virtual dyno for a moment and set each microphone to the same level,
    // so exLevel / inLevel / mechLevel mean the same thing for every engine.
    void calibrateLevels() {
        Engine t(spec, false);
        t.ignition = true; t.holdRpm = true; t.gasTarget = t.pedal = 1; t.heat = 1; t.turbo = 1; t.cold = 0;
        t.omega = spec.redline * 0.7 * 2 * PI / 60;
        double e = 0, i = 0, m = 0; int k = 0;
        OnePole hL, hR, hI; hL.set(35); hR.set(35); hI.set(35);
        const int warm = static_cast<int>(SR * 0.45), total = static_cast<int>(SR * 0.85);
        t.spec.exLevel = t.spec.inLevel = t.spec.mechLevel = t.spec.intakeHiss = 1; t.muteExtras = true;
        for (int s = 0; s < total; ++s) {
            double a, b, c, d; t.step(a, b, c, d);
            a = hL.hp(a); b = hR.hp(b); c = hI.hp(c);
            if (s > warm) { e += a * a + b * b; i += c * c; m += d * d; ++k; }
        }
        gEx = 1 / std::sqrt(e / k + 1e-12);
        gIn = 1 / std::sqrt(i / k + 1e-12);
        gMech = 1 / std::sqrt(m / k + 1e-12);
        // Air drag: what the engine really pulls near the redline holds the car just below its top speed.
        const int more = static_cast<int>(SR * 0.4);
        double pull = 0;
        t.omega = spec.redline * 0.97 * 2 * PI / 60;
        for (int s = 0; s < more; ++s) { double a, b, c, d; t.step(a, b, c, d); if (s >= more / 2) pull += t.torqueLP / (more - more / 2); }
        const double top = 0.97 * spec.vmax / 3.6;
        dragK = std::max(0.2 * peakTorque * gTop, pull * 0.94 * gTop - 0.12 * spec.mass) / (top * top);
    }
    bool muteExtras = false;

    // ---- geometry ------------------------------------------------------------
    double volume(double deg) const {
        const double a = deg * PI / 180;
        if (spec.kind == Kind::Rotary) return Vc + Vd * 0.5 * (1 - std::cos(a));
        const double s = crankR * std::sin(a);
        return Vc + pistonA * (crankR + rodL - crankR * std::cos(a) - std::sqrt(rodL * rodL - s * s));
    }
    // Opening of a valve (smooth cam) or port (quick, square-ish) at an angle, 0..1.
    double opening(double ph, double open, double close) const {
        double u = (ph - open) / (close - open);
        if (u <= 0 || u >= 1) return 0;
        double s = std::sin(PI * u);
        return spec.kind == Kind::FourStroke ? s * s * (1.35 - 0.35 * s * s) : std::sqrt(s);
    }

    // ---- the driver's feet ----------------------------------------------------------
    static double travel(double now, double to, double secondsUp, double secondsDown) {
        return now + clampd(to - now, -DT / secondsDown, DT / secondsUp);
    }
    void pedals() {
        pedal       = travel(pedal, gasTarget, spec.pedalTime, spec.pedalTime * 0.55);
        brake       = travel(brake, brakeTarget, 0.25, 0.12);
        clutchPedal = travel(clutchPedal, clutchTarget, 0.09, 0.11);
    }

    // ---- gearbox: what the driver's hand, foot and the gearbox do during a shift ----------
    void beginShift(int to) {
        shiftFrom = gear; shiftTo = to; shifting = true; swapped = false; shiftT = matchedT = 0;
        quick = spec.shiftTime < 0.1 && gear > 0 && to > gear;
        if (gear == 0) { bite = 0; locked = false; }
    }
    void swapGear() {
        gear = shiftTo; swapped = true; twist = 0;
        clunk = 6.0 + 9.0 * clampd(std::fabs(shaftT) / peakTorque, 0, 1);              // dogs / synchros engaging
    }
    void finishShift() {
        shifting = false; autoWait = std::max(0.30, userHold); userHold = 0;
        if (queued) { const int q = queued; queued = 0; shift(q); }
    }
    void gearbox() {
        alpha += ((omega - lastOmega) / DT - alpha) * DT * 70; lastOmega = omega;          // crank acceleration
        want = pedal; cutSpark = false;
        double biteTo = 1, open = 0.045, close = 0.12;
        launchHold = ignition && gear == 1 && !shifting && brake > 0.35 && pedal > 0.75;
        if (launchHold) launchAssist = 2.0; else if (launchAssist > 0) launchAssist -= DT;

        if (shifting) {
            shiftT += DT;
            const double S = spec.shiftTime, idleW = spec.idle * 2 * PI / 60, redW = spec.redline * 2 * PI / 60;
            const double wt = std::max(wheel * ratio(shiftTo), idleW);                     // crank speed the new gear needs
            if (shiftTo == 0) {                                                            // out of gear
                biteTo = 0; open = 0.025;
                if (bite < 0.05 || gear == 0) { swapGear(); bite = 1; locked = false; finishShift(); }
            } else if (quick) {                                                            // sequential / dual clutch, foot stays down
                cutSpark = !(swapped && omega < wt * 1.05) && shiftT < S * 1.2 + 0.15;
                open = S * 0.3; close = S * 0.6;
                biteTo = swapped ? 1 : 0;
                if (!swapped && bite < 0.1 && shiftT > S * 0.5) { swapGear(); locked = wt > idleW * 1.1; }
                if (swapped && bite > 0.99 && !cutSpark) finishShift();
            } else if (shiftTo > shiftFrom && shiftFrom > 0) {                              // foot lifts, clutch, lever, clutch, foot down
                want = swapped ? pedal * smooth01((bite - 0.25) / 0.6) : 0;
                biteTo = swapped || shiftT < 0.03 ? 1 : 0;
                close = S * 0.8;
                if (!swapped && bite < 0.05 && shiftT > S * 0.6) { swapGear(); locked = wt > idleW * 1.1; }
                if (swapped && bite > 0.99) finishShift();
            } else {                                                                       // down: blip the gas to match revs
                if (!swapped && bite < 0.05 && shiftT > S * 0.5) { swapGear(); locked = wt > idleW * 1.1; bite = 0; }
                const double ahead = omega + alpha * 0.050;                                 // where the revs are heading
                if (std::fabs(omega - wt) < 0.030 * redW) matchedT += DT;
                const bool ready = swapped && (matchedT > 0.012 || shiftT > S + 0.50);
                biteTo = ready ? 1 : 0; close = 0.10;
                const double blip = clampd(9.0 * (wt * 1.01 - ahead) / redW + 0.05, 0, 0.95);
                want = ready ? std::max(pedal * smooth01((bite - 0.2) / 0.6), blip * (1 - bite) * 0.4) : blip;
                if (ready && bite > 0.99) finishShift();
            }
        } else if (automatic) automaticShifts();
        bite = travel(bite, biteTo, close, open);

        // Traction control: closes the throttle a little and drops the odd spark.
        if (tcOn && gear > 0 && !launchHold && pedal > 0.03) {
            const double over = slip - 0.17;                                            // aim for the peak of the tyre's grip
            tcHeld = clampd(tcHeld + over * DT * (over > 0 ? 9 : 14), 0, 0.8);
            tcCut = clampd(tcHeld + 0.6 * over, 0, 0.9) * (tcHeld > 0 ? 1 : 0);
        } else tcHeld = tcCut = 0;
        want *= 1 - 0.8 * tcCut;
    }
    void automaticShifts() {
        if (autoWait > 0) { autoWait -= DT; flatT = 0; return; }
        const double red = spec.redline, r = rpm();
        if (!ignition || r < spec.idle * 0.7) return;
        if (gear == 0) { if (pedal > 0.03) shift(+1); return; }
        const double up = std::max(spec.idle * 1.8, red * (0.29 + 0.685 * pedal));
        const double down = red * std::max(0.17 + 0.55 * pedal, brake > 0.1 ? 0.32 + 0.34 * brake : 0.0);
        // Some cars run out of pull before they reach `up`.
        flatT = pedal > 0.02 && brake < 0.05 && r > red * 0.8 && accel < 0.1 ? flatT + DT : 0;
        if (gear < spec.gears && locked && pedal > 0.02 && (r > up || flatT > 0.5) && std::fabs(slip) < 0.25) shift(+1);
        else if (gear > 1 && gearRpm(gear - 1) < down) shift(-1);
    }

    // ---- idle control, limiter, turbo --------------------------------------------------
    // A cold engine catches a few cylinders at a time, flares up, then falls to a fast idle that
    // eases down as it warms. Engines with little room above idle flare less.
    void warmUp() {
        if (coolT > 0 && omega < 1 && (coolT -= DT) <= 0) { cold = 1; start(); }          // stood still for a moment
        cold += ignition && catchT <= 0 ? -cold * DT / 3.5 : (1 - cold) * DT / 60;
        const double room = clampd((spec.redline / spec.idle - 2) / 7, 0.2, 1);
        catching = goal = 1;
        if (holdRpm) return;
        goal += 0.25 * room * cold;                                     // fast idle
        if (startT < 0) return;
        if (catchT <= 0) startT += DT;
        if (spec.reductionStart) {
            catching = 0.85 + 0.15 * smooth01(startT / 0.14);
            goal += (0.18 + spec.startFlare * std::max(cold, 0.6)) * std::exp(-std::max(0.0, startT - 0.28) / 0.55);
            goal += (1 - smooth01((startT - 3) / 2)) * spec.startFast * drive.initialCold / spec.idle;
            if (startT > 5) startT = -1;
            return;
        }
        const double rise = 0.20, t = startT - rise - 0.25;
        catching = smooth01(startT / rise);
        goal += (0.45 + 0.95 * cold) * room * (t > 0 ? std::exp(-t / 0.80) : 1);
        goal = 0.8 + (goal - 0.8) * catching;
        if (startT > 5) startT = -1;
    }
    void controls() {
        warmUp();
        const double r = rpm(), red = spec.redline;
        thrLP += (want > thrLP ? kOpen : kClose) * (want - thrLP);

        // Idle governor: bleeds in just enough air (diesel: fuel) to keep the engine turning.
        const double err = clampd((spec.idle * goal - r) / spec.idle, -1, 1);
        rateLP += ((r - lastRpm) / (DT * spec.idle) - rateLP) * DT * 12;    // idle speeds gained per second
        lastRpm = r;
        if (ignition && !holdRpm && r < spec.idle * 2.2 && (thrLP < 0.03 || (spec.diesel && r < spec.idle)) && catchT <= 0 && !(gear > 0 && locked)
            && !(spec.diesel && idleTrim + 0.30 * err <= 0))            // no fuel left to take away
            idleTrim = clampd(idleTrim + clampd(err, -0.3, 0.4) * DT * (startT >= 0 ? 3 : 1) * (spec.diesel ? 0.35 : 0.014), 0.0005, spec.diesel ? 0.45 : 0.08);
        // A cold diesel gets a rich shot of fuel until it first reaches idle.
        if (starter > 0) firstFuel = spec.diesel && !plain;
        if (firstFuel && r > spec.idle * 0.97) { firstFuel = false; idleTrim = std::max(idleTrim, 0.16); }
        if (spec.diesel) { thr = clampd(std::max(thrLP, clampd(idleTrim + 0.30 * err, 0, 0.5)), 0, 1); idleAir = 0; }
        else             { thr = clampd(thrLP, 0, 1); idleAir = clampd(idleTrim + 0.012 * err - 0.002 * rateLP, 0, 0.12); }
        if (firstFuel) thr = std::max(thr, clampd(1.3 - 1.17 * r / spec.idle, 0.16, 0.7));      // full fuel first, eased down on the way to idle
        idleSpark = (r < spec.idle * 1.5 || settling) && thr < 0.05 ? clampd(1 + 2.5 * err, startT >= 0 ? 0.15 : 0.45, 1.25) : 1;
        plate = ignition ? std::min(1.0, plate + DT / 0.15) : 0;        // opening it in one step clicks
        thr *= plate; idleAir *= plate;
        if (spec.reductionStart && startT >= 0) {
            const double opening = smooth01(startT / 0.50);
            const double bypass = spec.cyl.size() >= 8 ? 0.006 : 0.0016;
            idleAir = bypass * (1 - opening) + idleAir * opening;
        }

        // Rev limiter: cuts the spark until the revs have dropped a little. Holding the brake
        // and the gas in first gear uses it as launch control, at a lower speed.
        const double lim = launchHold ? spec.idle + 0.42 * (red - spec.idle) : red;
        if (limiting) { limitHold -= DT; if (!holdRpm && limitHold <= 0 && r < lim * 0.978) limiting = false; }
        else if (r > lim && !holdRpm) { limiting = true; limitHold = 0.012; }

        // Overrun: most injected engines stop fuelling when you lift off, and ease it back in near idle.
        settling = starter > 0 || catchT > 0 || (settling && want < 0.02 && (warm < 1 || r > spec.idle * 1.5));
        overrun = !settling && want < 0.02 && thrLP < 0.08 && !spec.diesel && r > spec.idle * (overrun ? 1.5 : 2.0);
        fuelCut = clampd(fuelCut + DT * (overrun ? 7.0 : (want > 0.02 ? -40.0 : -4.0)), 0, 1);
        coasting = plain ? 0 : overrun || fuelCut > 0 ? coasting + DT : 0;
        if (spec.reductionStart && catchT > 0 && !motor.kick) {
            const double need = spec.coldTurns > 0 ? spec.coldTurns : 1.5 - 0.7 * drive.compact;
            if (!ignition || drive.turns >= std::min(1.05, need) + std::max(0.0, need - 1.05) * cold || kickT > 2) catchT = 0;
        } else if (catchT > 0) catchT -= DT;                                   // still cranking, not caught yet
        spark = ignition && !cutSpark && !limiting && catchT <= 0;

        if (starter > 0) {
            starter -= DT; kickT += DT;
            const bool held = spec.reductionStart && startT <= lightHold();
            if (r > spec.idle * (drive.bike ? 1.0 : 0.7) && catchT <= 0 && !held) starter = 0;
        }
        else if (ignition && !holdRpm && r < spec.idle * 0.35) {
            if (stallMode && !automatic) ignition = false;              // stalled: restart with the key
            else starter = 2.0;                                        // about to stall: crank it again
        }

        // Forced induction
        if (spec.blown == Blown::Turbo) {
            double drive = clampd(exFlow / exFlowRef, 0, 1.6);
            double target = std::min(1.0, std::pow(drive, 0.8) * (0.25 + 0.75 * thr));
            double tau = (target > turbo ? 0.55 : 0.85) * spec.spool;
            turbo += (target - turbo) * DT / tau;
            boost = spec.boostBar * 1e5 * turbo * turbo;
            if (lastThr - thrLP > 0.35 && boost > 0.22e5 && bovT <= 0 && spec.bov != Valve::None) {
                bovT = spec.bov == Valve::BlowOff ? 0.55 : 0.95;
                bovAmp = clampd(boost / (spec.boostBar * 1e5), 0, 1); bovPhase = 0;
            }
            if (spec.bov == Valve::BlowOff && bovT > 0.52) turbo -= turbo * DT / 0.135;      // loses 20% in 30 ms; at once clicks
            lastThr += (thrLP - lastThr) * DT * 9;
        } else if (spec.blown == Blown::Roots) {
            boost = spec.boostBar * 1e5 * smooth01(thr * 1.3) * clampd(r / red * 1.8, 0, 1);
        }
        double load = clampd(exFlow / exFlowRef, 0, 1);
        heat += (load - heat) * DT * 1.2;
    }
    bool spark = false;
    double kOpen = 0, kClose = 0;                                       // throttle plate speed

    // ---- combustion ------------------------------------------------------------
    // Called once per cycle: decides how much heat this charge will release and when.
    void armCombustion(Cylinder& c) {
        const double n = clampd(rpm() / spec.redline, 0, 1);
        const double fresh = clampd(c.mf / std::max(c.m, 1e-9), 0, 1), residual = 1 - fresh;
        const double fuelMix = 2.55e6;                                   // J per kg of mixture
        double eff = 1, late = 0;
        c.burning = false;

        if (spec.diesel) {
            if (!ignition || limiting || catchT > 0 || !c.fires) return;
            double full = c.mf * 1.75e6;
            c.Q = full * std::min(1.0, thr) * (1 + spec.burnVar * rng.gauss()) * c.trim;
            if (rpm() > spec.redline * 0.97) c.Q *= clampd((spec.redline * 1.03 - rpm()) / (spec.redline * 0.06), 0, 1);
            ignitionDelay(c, n, clampd(c.Q / std::max(full, 1e-9), 0.001, 1));
            c.burning = c.Q > 0; c.xb = 0;
            c.mf *= 1 - 0.9 * clampd(c.Q / std::max(full, 1e-9), 0, 1);      // oxygen used up
            return;
        }
        // Exhaust gas left in the cylinder slows and sometimes kills the burn -> lumpy idle.
        double dil = clampd((residual - 0.16) / 0.40, 0, 1);
        // Combustion is steadier at full load than at idle, but no two burns are alike.
        const double steady = 1 - 0.65 * clampd(pPlenum / PATM, 0, 1), luck = clampd(rng.gauss(), -2.5, 2.5);
        const double least = plain ? 0 : (1 - loose) * (1 - (1 - spec.topVar) * smooth01((n - 0.15) / 0.35));      // full at idle
        const double vary = spec.kind == Kind::Rotary ? 0 : 0.14 * least;              // more would stall the Rotary
        eff = 1 - 0.45 * dil + (std::max(vary, spec.burnVar * steady * 1.4) + 0.16 * dil + 0.10 * cold) * luck;
        bool cough = false;                                              // a cold misfire, too weak to pop
        bool fire = spark && !(rng.uni() < (dil - 0.62) * 0.9) && !(rng.uni() < tcCut * 0.5)
                    && !(cough = startT >= 0 && rng.uni() < 0.55 * (1 - catching) + 0.05 * cold);

        if (fire && fuelCut > 0) {
            // For a second after lifting, a crackle tune fires a few cylinders very late, straight into the exhaust.
            const double crackle = spec.crackle * std::max(0.0, 1 - coasting) * (1 - smooth01(brake / 0.5) * (1 - spec.brakeCrackle));
            if (rng.uni() < crackle * 0.45 * fuelCut) { late = 48 + 25 * rng.uni(); eff *= 0.95; }
            else if (rng.uni() < fuelCut) { banks[c.s.bank].fuel += c.mf * crackle * 0.6; return; }
        }
        if (!fire || !c.fires) {
            if (startT < 0 || (startT > 0 && thrLP > 0.05 && !cough)) banks[c.s.bank].fuel += c.mf * (0.25 + spec.crackle);        // unburnt mixture leaves
            return;
        }
        c.Q = c.mf * fuelMix * clampd(eff, 0.1, 1.25) * c.trim * idleSpark;
        if (spec.reductionStart && startT >= 0) {                           // the first burns are weaker
            const double first = spec.cyl.size() >= 8 || spec.mass < 450 ? 1.0 : 0.50 + 0.50 * spec.startOpen;
            c.Q *= first + (1 - first) * smooth01(startT / 0.30);
        }
        double adv = 9 + 17 * n + 6 * (1 - clampd(pPlenum / PATM, 0, 1)) - 6 * dil;
        if (spec.boostBar > 0) adv -= 5 * boost / (spec.boostBar * 1e5);
        c.burnStart = -adv + late - 7 * least * luck;                                  // a weak burn is also a late one
        c.burnDur = spec.burnDur * (1 + 0.55 * dil) * (1 + 0.08 * steady * rng.gauss());
        c.burning = true; c.xb = 0;
        c.mf *= 0.02;                                                    // burnt: no longer fresh mixture
    }

    // Diesel fuel needs a moment in the hot air before it lights, and what went in by then burns at once:
    // the knock. The wait barely depends on how much fuel follows, so the knock grows less with the gas
    // than the heat does. Hot, dense air under load shortens it. (A standard ignition delay formula.)
    void ignitionDelay(Cylinder& c, double n, double load) {
        const double inject = -13 - 17 * n, V = volume(inject + 3), squeeze = std::pow(c.V / V, GAM);
        const double bar = c.P * squeeze / 1e5, T = c.T * squeeze * V / c.V, degPerMs = rpm() * 6e-3;
        const double ms = clampd(3.45 * std::exp(2100 / T) * std::pow(bar, -1.02), 0.15, 2.5) * (1 + 0.10 * rng.gauss());
        const double wait = std::min(ms * degPerMs, 30.0);
        c.burnStart = inject + wait;
        c.premixed = std::min(0.8, 0.22 * std::tanh(0.028 * wait / 0.22) / load);      // only so much finds air in time
        c.flash = 0.35 * degPerMs + 1.5;
        c.burnDur = 40 + 30 * load;
    }

    double burnHeat(Cylinder& c, double ph) {                            // ph: -360..360 around TDC
        if (!c.burning || ph < c.burnStart) return 0;
        double u = (ph - c.burnStart) / c.burnDur, x;
        if (u >= 1) { x = 1; c.burning = false; }
        else {
            x = 1 - std::exp(-6 * u * u * u);
            if (spec.diesel) {                                           // premixed "clack", then the slow burn
                const double p = clampd((ph - c.burnStart) / c.flash, 0, 1);
                x = c.premixed * p * p * (3 - 2 * p) + (1 - c.premixed) * (1 - std::exp(-4.6 * u * std::sqrt(u)));
            }
        }
        double dq = c.Q * std::max(0.0, x - c.xb);
        c.xb = std::max(c.xb, x);
        return dq;
    }

    // Shared by all engine types: compression/expansion, heat release, wall losses, crank torque.
    void compress(Cylinder& c, double Vn, double ph, double dTheta, double under, double& torque, double& knock) {
        const double P0 = c.P, r = (Vn - c.V) / Vn;
        c.P *= 1 - GAM * r + 0.5 * GAM * (GAM - 1) * r * r;
        double dq = burnHeat(c, ph);
        c.T = c.P * Vn / (c.m * RGAS);
        const double hA = 1500 * pistonA * (0.25 + c.P * 4e-7) * (0.4 + omega * 2.2e-3);
        dq -= hA * (c.T - 460) * DT * 2.2 * spec.walls;
        c.P += (GAM - 1) * dq / Vn;
        if (c.P < 3000) c.P = 3000;
        if (dTheta > 1e-7) torque += (0.5 * (P0 + c.P) - under) * (Vn - c.V) / dTheta;
        knock += c.P - P0;
        c.V = Vn;
    }

    void advanceHiss(double speed) {
        suction = 0;
        hissDepth += (0.32 + 0.68 * smooth01(thr / 0.18) - hissDepth) * DT * 20;
        const bool coast = want < 0.02 && rpm() > 1.45 * spec.idle;
        const bool active = ignition && startT < 0 && starter <= 0 && catchT <= 0 && !coast && !overrun && coasting == 0;
        hissBlend = clampd(hissBlend + DT * (active ? 15 : -200), 0, 1);

        // The noise travels at the speed of the original pressure waves.
        for (size_t i = 0; i < headers.size(); ++i) {
            hissHeaders[i].pipe.receive(speed, headers[i].pipe.shF);
            hissHeaders[i].U = 0;
        }
        for (size_t i = 0; i < banks.size(); ++i)
            for (size_t j = 0; j < banks[i].pipes.size(); ++j)
                hissBanks[i].pipes[j].receive(speed, banks[i].pipes[j].shF);
    }


    void exhaustFlow(Cylinder& c, double A) {
        Header& h = headers[c.header];
        if (A <= 1e-9) { c.Ux = 0; return; }
        double Up;
        const double Pp = PATM + 2 * h.pipe.outB + h.pipe.Z * (h.Ulast - c.Ux);
        const double md = valveFlow(c.P, c.T, c.V, Pp, 850, h.pipe.Z, A, Up);
        moveMass(c, md, 850, 0);
        const double dry = Up;
        Up *= (1 + 0.04 * rush * spec.exNoise * rng.bi());        // turbulent jet at the valve
        if (shapeHiss()) {
            const double burst = smooth01((c.P - Pp) / PATM);      // keep more of the first rush
            hissHeaders[c.header].U += 0.32 * hissDepth * (1 - 0.36 * burst) * (Up - dry);
        }
        c.Ux = Up; h.U += Up;
        exFlow += std::max(0.0, md) * DT * 6;
    }

    // Move mass across a cylinder boundary (md > 0 leaves). fresh: share of incoming gas that can burn.
    void moveMass(Cylinder& c, double md, double Tin, double fresh) {
        const double dm = md * DT;
        if (dm >= 0) {
            double f = std::min(0.5, dm / c.m);
            c.P -= GAM * RGAS * c.T * dm / c.V;
            // Two-stroke ports aim the fresh charge away from the exhaust, so mostly burnt gas leaves first.
            const double lost = spec.kind == Kind::TwoStroke ? 0.3 : 1.0;
            c.m *= 1 - f; c.mf = std::min(c.mf * (1 - f * lost), c.m * 0.97);
        } else {
            c.P -= GAM * RGAS * Tin * dm / c.V;
            c.m -= dm; c.mf -= dm * fresh;
        }
        c.P = std::max(c.P, 3000.0);
        c.T = c.P * c.V / (c.m * RGAS);
    }

    // ---- four-stroke piston and rotary -------------------------------------------
    void stepFourStroke(Cylinder& c, double dTheta, double& torque, double& knock, double& runnerFlow) {
        double sh = thetaDeg - c.s.fireDeg;
        if (sh < 0) sh += cycle;
        const double a = sh * norm;                                      // 0..720, 0 = firing TDC
        const double ph = a > 360 ? a - 720 : a;
        if (c.lastPh < -75 && ph >= -75) armCombustion(c);
        if (spec.pumpInjector && running > 0 && !muteExtras) {
            // Injector follower load, then needle closure.
            if (c.lastPh < -14 && ph >= -14)
                cam += running * c.trim * (0.8 + 0.3 * camNoise.bi());
            if (c.lastPh < 8 && ph >= 8 && c.Q > 0 && c.burning)
                seat += running * (0.6 + 0.8 * thr) * (1 + 0.25 * camNoise.bi());
        }
        valveTicks(c, a);
        c.lastPh = ph;

        compress(c, volume(a), ph, dTheta, PATM, torque, knock);
        exhaustFlow(c, Aex * opening(a, spec.evo, spec.evc));

        c.runner.arrive(1.0);
        double Up = 0;
        const double Aiv = Ain * opening(a, spec.ivo, spec.ivc);
        if (Aiv > 1e-9) {
            const double Pp = PATM + 2 * c.runner.outB;
            const double md = valveFlow(c.P, c.T, c.V, Pp, 315, c.runner.Z, Aiv, Up);
            intakeMass(c, md);
        }
        finishRunner(c, Up, runnerFlow);
    }

    void intakeMass(Cylinder& c, double md) {
        if (md >= 0) { c.back += md * DT * (1 - c.mf / c.m); moveMass(c, md, 315, 1); }
        else {
            double burnt = std::min(c.back, -md * DT);                    // re-breathes its own exhaust first
            c.back -= burnt;
            moveMass(c, md, 315 + 250 * burnt / std::max(1e-12, -md * DT), 1 - burnt / std::max(1e-12, -md * DT));
        }
    }
    void finishRunner(Cylinder& c, double Up, double& runnerFlow) {
        if (shapeHiss()) {
            const double draw = std::max(0.0, -Up);
            suction += cyls.size() > 4 ? draw * draw * draw : draw;
        }
        const double plen = pPlenum - PATM;
        const double inF = c.runner.outB + c.runner.Z * Up;
        double inB = plen - c.runner.outF;
        const double push = c.runner.outF - inB;
        if (spec.runnerLoss > 0 && push > 0) {                            // stops the runners from ringing on
            const double Z = c.runner.Z, k = 0.595 * spec.runnerLoss / (c.runner.S * c.runner.S);     // half the air density
            inB = c.runner.outF - Z * (std::sqrt(Z * Z + 4 * k * push) - Z) / (2 * k);
        }
        runnerFlow += (c.runner.outF - inB) * c.runner.Y;
        c.runner.send(inF, inB);
    }

    // ---- two-stroke: ports plus crankcase pumping ----------------------------------
    void stepTwoStroke(Cylinder& c, double dTheta, double& torque, double& knock, double& runnerFlow) {
        double a = thetaDeg - c.s.fireDeg;
        if (a < 0) a += 360;
        const double ph = a > 180 ? a - 360 : a;
        if (c.lastPh < -75 && ph >= -75) armCombustion(c);
        c.lastPh = ph;

        const double Vn = volume(a);
        const double Vcc = 2.5 * Vd - (Vn - Vc), VccOld = 2.5 * Vd - (c.V - Vc);
        c.Pcc *= std::pow(VccOld / Vcc, 1.35);
        if (motor.kick && omega < 1) c.P += (PATM - c.P) * DT * 6;      // between two kicks it leaks past the rings
        compress(c, Vn, ph, dTheta, c.Pcc, torque, knock);
        if (spec.reductionStart && c.burning && c.xb > 0) boot.fired = true;
        exhaustFlow(c, Aex * 2.3 * opening(a, spec.evo, 360 - spec.evo));

        // transfer ports: crankcase -> cylinder
        const double At = Ain * 1.9 * opening(a, spec.ivo, 360 - spec.ivo);
        if (At > 1e-9) {
            double U;
            const double md = valveFlow(c.P, c.T, c.V, c.Pcc, 330, GAM * c.Pcc * DT / Vcc, At, U);
            intakeMass(c, md);
            c.Pcc += GAM * RGAS * 330 * md * DT / Vcc;
        }
        // reed valve: intake -> crankcase, one way only
        c.runner.arrive(1.0);
        double Up = 0;
        const double Pp = PATM + 2 * c.runner.outB;
        if (Pp > c.Pcc) {
            const double md = valveFlow(c.Pcc, 330, Vcc, Pp, 305, c.runner.Z, Ain * 1.1, Up);
            c.Pcc -= GAM * RGAS * 305 * md * DT / Vcc;
        }
        finishRunner(c, Up, runnerFlow);
    }

    // ---- intake manifold, throttle and air inlet -------------------------------------
    double pickupHiss() const { return 1 - (1 - spec.startHiss) * fresh; }

    void stepIntake(double runnerFlow, double& in) {
        duct.arrive(1.0);
        // The duct's engine end is at the throttle, its far end is the open inlet.
        const double open = spec.diesel ? 1.0 : std::min(1.0, 0.0004 + idleAir + std::pow(thr, 1.7));
        const double plenum = pPlenum;
        double Ud = 0;
        const double md = valveFlow(pPlenum, 320, Vpl, PATM + boost + 2 * duct.outB, 310, duct.Z, Athr * open, Ud);
        const double Pup = md >= 0 ? pPlenum : PATM + boost + 2 * duct.outB;
        pPlenum += 1.4 * DT / Vpl * (runnerFlow * pPlenum - md / std::max(1e-3, Pup) * RGAS * 312 * Pup);
        if (omega < 5) pPlenum += (PATM - pPlenum) * DT * 3;
        pPlenum = clampd(pPlenum, 0.12 * PATM, 6 * PATM);
        throttleFlow += 0.02 * (-md - throttleFlow);

        inNoise.a = inDull + (inBright - inDull) * rush;
        const double hiss = inNoise.lp(rng.bi()) * std::fabs(Ud) * duct.Z * 0.05 * rush * spec.intakeHiss * pickupHiss();
        const double back = -ductTip.lp(duct.outF) * 0.96;
        const double inside = muteExtras || plain ? 0 : ease * (1 - loose);          // levels are set with the plain hiss
        in = duct.outF + back + hiss * (1 - inside);
        duct.send(duct.outB + duct.Z * Ud + hiss * inside, back);
        if (!shapeHiss()) return;

        // Estimate the returning hiss with a second duct at the same plenum pressure.
        quietDuct.arrive(1.0);
        double quietFlow = 0;
        valveFlow(plenum, 320, Vpl, PATM + boost + 2 * quietDuct.outB, 310, duct.Z, Athr * open, quietFlow);
        const double reflected = -quietTip.lp(quietDuct.outF) * 0.96;
        const double clean = quietDuct.outF + reflected;
        quietDuct.send(quietDuct.outB + duct.Z * quietFlow, reflected);

        // Give the same noise draw a gentle pulse from cylinder suction.
        const double pulse = inletPulse.relative(suction, 1e-12, 2);
        const double draw = std::max(0.0, -quietFlow) + 0.32 * std::max(0.0, quietFlow);
        const double source = inNoise.z * draw * duct.Z * 0.05 * rush * spec.intakeHiss * pickupHiss();
        const double wave = hissLoss.lp(inletDelay.read(duct.D)) * duct.g;
        inletDelay.write(source * (1 + 0.16 * (pulse - 1)));
        const double low = hissTip.lp(wave);
        const double target = 0.33 * (in - clean) + 0.20 * (wave - low + 0.075 * low);
        hissDelta[2] = hissDepth * (target - (in - clean)) * gIn * spec.inLevel;
    }

    // ---- exhaust system ----------------------------------------------------------------
    void stepExhaust(double& exL, double& exR) {
        exL = exR = 0;
        exFlow -= exFlow * DT * 6;
        // 0 with no flow, 1 from about 70% of the redline at full load.
        fresh = plain || spec.diesel ? 0 : starter > 0 || catchT > 0 ? 1 : std::max(0.0, fresh - DT / 1.5);
        const double pull = clampd(exFlow / rushRef, 0, 1), load = inCabin || plain ? 1 : std::max(pull, fresh);
        if (!plain) loose += (spec.bare * clampd(2 * pull - 1, 0, 1) - loose) * DT / 0.4;
        // A diesel knocks and hisses in full, except rolling along with little gas.
        ease = plain ? 0 : !spec.diesel ? 1 - fresh : inCabin ? 0 : clampd(vel / 5, 0, 1) * clampd(2 - 2 * load, 0, 1);
        // Turbulence grows faster than the flow and gets brighter with it. Some is always left,
        // but it takes 2 s to build up after a start.
        warm = plain ? 1 : starter > 0 || catchT > 0 ? 0 : std::min(1.0, warm + DT / 2);
        const double least = 0.20 + 0.24 * warm;
        calm += (least + (1 - least) * load * load - calm) * DT / 0.15;
        rush = load + ease * (calm - load);
        if (spec.pumpInjector && !muteExtras) rush += running * (0.09 + 0.59 * pull - rush);
        air += ((catchT > 0 ? 0.3 : 1) - air) * DT * 20;                         // only a little air moves before the first burn
        rush *= air;
        const double bright = exDull + (exBright - exDull) * rush;
        // An open pipe end sends the lowest notes back in. The faster the gas, the more of them escape.
        const double held = (0.12 - 0.064 * ease) * (1 - load), burble = 1 + ease * (1 - load) * (1 - load);      // burble: the pulses stand out more at low load
        propagate(headers, banks, exL, exR, held, burble, bright, load, false);
        if (shapeHiss()) {
            hissDelta[0] = hissDelta[1] = 0;
            propagate(hissHeaders, hissBanks, hissDelta[0], hissDelta[1], held, burble, bright, load, true);
        }
    }

    double tipNoise(Bank& b, const Pipe& p, double back, double bright, double load, double inside) {
        const double flow = std::fabs(p.outF - back);
        b.flow += (flow - b.flow) * DT * 6;
        const double gust = 0.8 * spec.puffs * ease * (1 - load);
        const double puff = 1 - gust + gust * std::min(flow / (b.flow + 1e-9), 4.0);   // at low load it hisses in puffs
        b.n1.a = bright;
        double nz = b.n1.lp(rng.bi()); nz -= b.n2.lp(nz);
        nz *= flow * puff * 0.022 * rush * spec.exNoise * pickupHiss();
        nz *= 1 - (1 - spec.idleHiss) * ease * (1 - load);
        if (!shapeHiss()) return nz;

        // Follow the bank pulse up to the point where the noise enters the last pipe.
        double release = 0;
        for (int h : b.heads) release += std::max(0.0, headers[h].pipe.outF);
        b.travel.write(release);
        const double delay = std::max(1.0, (b.distance - inside * p.D) / (0.86 + 0.18 * heat));
        const double beat = b.pulse.relative(b.travel.read(delay), 1e-6, 2.1);
        const double outward = smooth01(0.5 + 0.5 * (p.outF - back) / (b.flow + 1e-6));
        const double jet = nz * (0.63 + 0.37 * outward) * (1 + 0.29 * (beat - 1));
        const double target = 0.72 * jet + 0.28 * b.swirl.lp(jet);
        b.tipDelta = hissDepth * (nz - 0.69 * target);
        return nz;
    }

    // Run the same junctions and reflections for the exhaust and the noise to subtract.
    void propagate(std::vector<Header>& heads, std::vector<Bank>& outlets, double& exL, double& exR,
                   double held, double burble, double bright, double load, bool noiseOnly) {
        for (auto& b : outlets) {                                            // headers meet at the collector
            Pipe& p0 = b.pipes[0];
            double num = p0.Y * p0.outB, den = p0.Y;
            for (int h : b.heads) { num += heads[h].pipe.Y * heads[h].pipe.outF; den += heads[h].pipe.Y; }
            b.pj = (2 * num + (noiseOnly ? 0 : afterfire(b))) / den;
        }
        const size_t np = outlets[0].pipes.size();
        for (auto& b : outlets) for (int h : b.heads) {
            Header& H = heads[h];
            H.pipe.send(H.pipe.outB + H.pipe.Z * H.U, b.pj - H.pipe.outF);
            H.Ulast = H.U;
        }
        for (auto& b : outlets) b.fIn = b.pj - b.pipes[0].outB;

        for (size_t k = 0; k < np; ++k) {
            if (k + 1 < np) {
                double avg = 0;
                for (auto& b : outlets) {
                    Pipe &p = b.pipes[k], &q = b.pipes[k + 1];
                    b.pj = 2 * (p.Y * p.outF + q.Y * q.outB) / (p.Y + q.Y);
                    avg += b.pj;
                }
                avg /= static_cast<double>(outlets.size());
                const double mix = static_cast<int>(k) == spec.crossAfter ? spec.crossMix : 0;
                for (auto& b : outlets) {
                    Pipe &p = b.pipes[k], &q = b.pipes[k + 1];
                    const double pj = b.pj + mix * (avg - b.pj);
                    const double nextIn = pj - q.outB;
                    p.send(b.fIn, pj - p.outF);
                    b.fIn = nextIn;
                }
            } else {
                for (size_t i = 0; i < outlets.size(); ++i) {             // the tailpipe tip
                    Bank& b = outlets[i];
                    Pipe& p = b.pipes[k];
                    const double low = b.tip.lp(p.outF), back = -low * 0.88;
                    double rad = (p.outF - low) * burble + (0.12 - held) * spec.deep * low;
                    if (spec.idleEdge > 0) {
                        const double idle = ease * (1 - smooth01((rpm() / spec.idle - 1.2) / 1.8));
                        rad += spec.idleEdge * idle * (0.22 * rad + b.edge.hp(rad));
                    }
                    const double inside = muteExtras || plain ? 0 : ease * (1 - loose);
                    const double nz = noiseOnly ? banks[i].tipDelta : tipNoise(b, p, back, bright, load, inside);
                    rad += nz * (1 - inside); b.fIn += nz * inside / burble;      // hiss from inside the tailpipe takes on its sound
                    p.send(b.fIn, back);
                    rad = b.air.lp(rad);
                    if (b.flight > 0) { b.path.write(rad); rad = b.path.read(b.flight); }
                    exL += rad * b.panL; exR += rad * b.panR;
                }
            }
        }
    }

    // Unburnt mixture lighting up in the hot exhaust: the pops and bangs.
    double afterfire(Bank& b) {
        b.fuel -= b.fuel * DT * (1.6 + 40 * spec.catalyst);
        if (b.popEnv < 0.02) {
            const double unit = Vd * 1.2;
            const double f = b.fuel / unit;
            if (f > 0.15 && heat > 0.12 && rng.uni() < DT * std::min(f, 6.0) * 7.0 * (0.15 + spec.crackle)) {
                b.popAmp = std::min(f, 4.0) * (0.25 + rng.uni()) * unit * 55000;
                b.popEnv = b.popTail = 1; b.popRise = 0; b.popTau = 0.0010 + 0.0022 * rng.uni();
                b.fuel *= 0.35;
            }
        }
        if (b.popTail <= 1e-4) return 0;
        b.popEnv  -= b.popEnv * DT / b.popTau;
        b.popTail -= b.popTail * DT / (b.popTau * 4);
        b.popRise += (1 - b.popRise) * DT / 0.00012;
        // The burning pocket swells, then shrinks again as it cools: a crack, not a thud.
        // Limited so it never exceeds a strong blowdown pulse.
        const double swell = (b.popEnv - 0.25 * b.popTail) * b.popRise;
        return clampd(b.popAmp * 1.25 * swell, -0.25, 0.60) * (1 + 0.5 * rng.bi()) * (0.25 + 0.75 * warm) * (plain || spec.kind == Kind::Rotary ? 1 : clampd(rpm() / spec.idle - 1, 0.3, 1));     // softer right after a start and near idle
    }

    // ---- a loose flap ---------------------------------------------------------------------
    // Gas pressure pushes the flap open, the pressure drops, the flap slaps shut, and again.
    // Nothing times it: the pitch comes from its tension, which is never steady.
    double flapSound() {
        const double n = clampd(rpm() / spec.redline, 0, 1);
        tank += DT * (thr > 0.05 ? (0.25 - tank) / 3.0 : (1 - tank) / 1.2);               // a long one runs out of pressure
        if (leak > 0) leak -= DT; else if (thr < 0.05 && rng.uni() < DT * 0.35) leak = 0.05 + 0.15 * rng.uni();
        const double to = std::sqrt(thr) * (1.3 + 1.7 * tank) * (spark ? 1 : 0.3) + (leak > 0 ? 1.25 : 0);
        push += (to - push) * DT / (to > push ? 0.02 : 0.25);

        const double tune = (50 + 45 * n) * (0.45 + 0.35 * std::min(push, 3.0)) * std::exp(30 * sway.lp(rng.bi()));      // Hz
        const double w = 2 * PI * tune, open = 0.1 * std::tanh(25 * std::max(0.0, flapX)), flow = open * std::sqrt(gut);
        gut = std::max(0.0, gut + DT * (90 * (push - gut) - 3500 * flow));
        const bool shut = flapX < 0;
        flapV += DT * (w * w * (gut - grip - flapX * (shut ? 4 : 1)) - w * (shut ? 1.6 : 0.25) * flapV);
        flapX += DT * flapV;
        if (!shut && flapX < 0) grip = 1 + 0.22 * rng.uni() * (rng.uni() < 0.12 * (1.6 - tank) ? 2 : 1);                  // sticks a little differently each time

        const double jet = flow * (1 + 0.10 * wet.lp(rng.bi()));                           // the air is turbulent
        const double y = soft.lp((jet - flowWas) * SR / 2000); flowWas = jet;
        return y + 0.7 * cheeks.run(y);
    }

    // ---- crankshaft, clutch, gearbox, car -----------------------------------------------
    double ratio(int g) const {
        if (g <= 0) return 0;
        if (spec.gears == 1) return gTop;
        double u = static_cast<double>(spec.gears - g) / (spec.gears - 1);
        return gTop * std::pow(spec.spread, std::pow(u, 1.12));
    }
    void stepCrank(double gasTorque) {
        const double n = omega * 60 / (2 * PI) / spec.redline;
        const double vol = spec.litres * 1e-3 * (spec.kind == Kind::Rotary ? 2 : 1);
        const double fmep = (0.55 + 0.45 * n + 0.75 * n * n) * 1e5 * spec.friction;
        const double strokes = spec.kind == Kind::TwoStroke ? 2 * PI : 4 * PI;
        double T = gasTorque;
        double drag = fmep * vol / strokes;
        if (spec.blown == Blown::Roots) drag += 0.10 * boost * vol / strokes * 4;
        T -= omega > 0.5 ? drag : drag * omega * 2;

        if (spec.reductionStart) T += motor.kick ? boot.step(omega, cold, cranking()) : drive.step(spec, omega, cold, cranking());
        else if (cranking()) T += std::max(0.0, starterFree() - omega) * peakTorque * (0.09 - 0.022 * cold) / motor.turn;
        torqueLP += (T - torqueLP) * DT * 14;
        showT += (T - showT) * DT * 5;

        double load = 0;
        if (spec.propeller) {
            const double wr = spec.redline * 0.97 * 2 * PI / 60;
            load = peakTorque * 0.92 * (omega / wr) * (omega / wr);
        } else {
            load = clutchTorque();
            stepCar(load * ratio(gear) * 0.94);
        }
        if (!holdRpm) omega = std::max(0.0, omega + (T - load) / spec.inertia * DT);
        else if (glideT > 0) { omega += (holdOmega - omega) * std::min(1.0, DT / glideT); glideT -= DT; }
    }

    // The clutch is a friction plate in series with a springy driveline. It locks once both
    // sides turn together, and slips when asked for more torque than it is clamped for.
    double clutchTorque() {
        if (gear == 0) { twist = shaftT = 0; locked = false; return 0; }
        const double idleW = spec.idle * 2 * PI / 60, redW = spec.redline * 2 * PI / 60;
        const double wg = wheel * ratio(gear), d = omega - wg;
        double engage = bite * (1 - smooth01(clutchPedal * 1.15));
        if (locked && !shifting && (wg < idleW * 0.90 || (pedal < 0.03 && wg < idleW * 1.12))) locked = false;
        if (!locked) {
            // The automatic slips its clutch like a torque converter. With stalling off, the manual
            // clutch keeps the old launch assist; with it on, the manual clutch is pure friction.
            if (automatic || !stallMode || launchAssist > 0) {
                const double lift = std::pow(pedal, 1.3);
                const double bitePoint = idleW * 1.42 * (1 - lift) + (idleW + 0.34 * (redW - idleW)) * lift;
                engage *= launchHold ? 0 : smooth01((omega - 0.82 * bitePoint) / (0.55 * bitePoint));
            } else if (launchHold) engage = 0;
            const bool spin = launchAssist > 0 && slip > 0.3;                    // locked to spinning wheels, the revs would drop with them
            if (!spin && std::fabs(d) < 0.012 * redW && wg > idleW * 1.15 && bite > 0.9 && clutchPedal < 0.1) locked = true;
        }
        const double cap = peakTorque * 2.3 * engage * std::sqrt(engage);
        if (cap < 1e-6) { twist = shaftT = 0; return 0; }
        const double wn = 2 * PI * (3.6 + 0.9 * gear), K = spec.inertia * wn * wn, C = 2 * 0.24 * spec.inertia * wn;
        twist += d * DT;
        double Ts = K * twist + C * d;
        if (std::fabs(Ts) > cap) { Ts = Ts > 0 ? cap : -cap; twist = (Ts - C * d) / K; }
        shaftT = Ts;
        return Ts;
    }

    // Driven wheels and car are separate, joined by tyre grip, so the wheels can spin or lock.
    void stepCar(double drive) {
        const double m = spec.mass, mw = m * 0.05;
        slip = (wheel - vel) / std::max(1.5, std::max(wheel, vel));
        tyreF = m * 9.81 * spec.grip * std::sin(1.5 * std::atan(8.5 * slip));
        const double stop = brake * std::min(9.0, spec.grip * 10.5) * m;
        const double before = vel;
        wheel += DT / mw * (drive - tyreF - 0.35 * stop * clampd(wheel * 8, 0, 1));
        vel   += DT / m * (tyreF - 0.65 * stop * clampd(vel * 8, 0, 1) - 0.12 * m * clampd(vel * 4, 0, 1) - dragK * vel * vel);
        if (wheel < 0) wheel = 0;
        if (vel < 0) vel = 0;
        accel += ((vel - before) / DT - accel) * DT * 12;                  // smoothed for the g-meter
    }

    // ---- valve train, block, starter, gears -----------------------------------------------
    void valveTicks(Cylinder& c, double a) {
        const double prev = c.lastPh < 0 ? c.lastPh + 720 : c.lastPh;
        if (spec.kind != Kind::FourStroke) return;
        const double n = 0.25 + rpm() / spec.redline, loud = spec.diesel || spec.propeller || spec.plain ? n * n : n * (1 + 0.2 * n);
        if (prev < spec.ivc && a >= spec.ivc) tick += loud * (0.7 + 0.5 * rng.uni());
        if (prev < spec.evc && a >= spec.evc && prev > 90) tick += loud * (0.5 + 0.5 * rng.uni());
    }
    void stepMechanical(double knock, double& mech) {
        const double k = knockHp.hp(knock) * 2.2e-4;
        clunk -= clunk * DT * 420;
        // A diesel knocks almost as hard at idle as under load, and the whole block rings with it.
        double low = 1, knocks = k, ring = 0;
        if (spec.diesel && !plain) {
            const double top = 0.7 * spec.redline;
            low = 1 + (std::max(1.0, top / std::max(rpm(), 0.9 * spec.idle)) - 1) * (1 - ease * (0.2 + 0.8 * thrLP));
            const double f = inCabin ? 0 : clampd((low - 1) / (top / spec.idle - 1), 0, 1);      // 1 at idle, 0 at high revs
            knocks *= 1 + 3 * f;
            ringing = std::max(ringing * (1 - DT / 0.014), std::fabs(k));
            ring = ringLp2.lp(ringLp1.lp(rng.bi())) * ringing * 3 * f * (1 + 3 * f) * low;
        }
        const double ex = (knocks + tickLp.lp(tick * (0.6 + rng.bi())) * 2.0) * low + clunk * (0.7 + 0.6 * rng.bi());
        tick -= tick * DT * 2600;
        double y = ring + res[0].run(ex) * 1.2 + res[1].run(ex) + res[2].run(ex) * 0.8;
        mech = mechLp.lp(y) * gMech * spec.mechLevel;
        if (muteExtras) return;
        if (spec.pumpInjector) {
            cam -= cam * DT / 0.007;
            seat -= seat * DT / 0.0016;
            const double rattle = head.run(camNoise.bi() * cam);
            const double tap = needle.run(camNoise.bi() * seat);
            const double speed = rpm() / spec.redline;
            mech *= 1 - running * (0.48 + 0.33 * turbo);
            mech += (0.30 + 1.65 * speed + 0.45 * turbo) * (2.5 * rattle + 1.16 * tap);
        }

        if (spec.chatter > 0) {                                             // chain, clutch and gears: many small loose hits per turn
            if (chain.uni() < rpm() * 0.4 * DT) link += 0.3 + chain.uni();
            link -= link * DT * 9000;
            const double y = 3 * spec.chatter * std::min(1.0, spec.idle / rpm()) * link * chain.bi();      // drowned out at speed
            mech += (links[0].run(y) + 0.8 * links[1].run(y)) * (motor.kick ? puffing : 1);
        }
        mech += starterSound();
        if (spec.dryClutch > 0) mech += clutchRattle();
        if (spec.gearWhine > 0 && gear > 0 && !spec.propeller) {            // straight-cut gears
            phGear += wheel * gTop * (1.6 + 0.12 * gear) * 7.0 * DT;
            if (phGear > 2 * PI) phGear -= 2 * PI * std::floor(phGear / (2 * PI));
            const double l = 0.3 + clampd(std::fabs(shaftT) / peakTorque, 0, 1);
            mech += (std::sin(phGear) + 0.4 * std::sin(2 * phGear)) * spec.gearWhine * l * 0.05 * clampd(vel / 25, 0, 1);
        }
    }
    // Loose plates clink in their basket when no torque presses them against it: at idle, and most with
    // the clutch pulled in. Above idle they are flung outwards and go quiet.
    double clutchRattle() {
        const double idleW = spec.idle * 2 * PI / 60;
        const double unloaded = 1 - clampd(5 * std::fabs(shaftT) / peakTorque, 0, 1);
        const double slow = 1 - smooth01((omega / idleW - 1.3) / 2.7);
        // Single knocks that make the metal ring. Noise bursts sound like static here.
        if (plates.uni() < DT * omega * 0.9 * (1 + 0.8 * std::cos(thetaDeg * PI / 180))) clink += 0.2 + 0.8 * plates.uni();
        clink -= clink * DT * 6000;
        const double y = basket[0].run(clink) + 0.7 * basket[1].run(clink) + 0.4 * basket[2].run(clink);
        return y * spec.dryClutch * unloaded * slow * (0.55 + 0.45 * clutchPedal);
    }
    // Offset reduction starter. Shaft speeds in rad/s, torque referred to the crank.
    struct ReductionDrive {
        static constexpr double driven = 44, armature = 10;
        double ring = 114, ratio = 1, size = 1, initialCold = 1;
        double time = 0, turns = 0, w = 0, current = 0, load = 0, twist = -0.002;
        double impact = 0, force = 0, overrun = 0, release = 0, tap = 0, coastGain = 1;
        bool powered = false, active = false;
        bool bike = false, sprag = false;
        Biquad rod, airLp, block, bell, cover, mount, head, shell, low; OnePole high, airHp;
        double clatter = 0, chunk = 0, rap = 0, knock = 0, blow = 0, song = 0, wander = 0, stress = 0, settle = 0, worn = 0, cylinderLoad = 1, compact = 0, heavy = 0;
        double caseSound(double torque, double pickup, Rng& rng) {
            const double vibration = std::max(0.0, torque / cylinderLoad - 24) / 110;
            stress += (vibration - stress) * DT * (vibration > stress ? 1000 : 100);
            settle += (stress - settle) * DT * (stress > settle ? 20 : 1);       // the block rattles on while the revs settle
            const double shake = std::min(0.3 * stress + 3 * settle, 1.5) * rng.bi();
            return (0.04 + (bike ? 0.075 : 0.15) * compact) * pickup * (1.4 * mount.run(shake) + 0.8 * head.run(shake));
        }

        void engage(const EngineSpec& s, double cold) {
            *this = ReductionDrive{};
            const double each = s.litres / s.cyl.size();
            ring = std::round(114 * clampd(std::pow(s.litres / 3, 0.2), 0.7, 1.6));
            const double pinion = std::round(clampd(10 * std::sqrt(0.5 / each), 8, 13));
            ratio = ring / pinion * driven / armature;
            size = std::pow(s.litres / 3, 0.67) * std::sqrt(s.compression / 8.8) * (s.diesel ? 1.4 : 1);
            initialCold = cold; worn = clampd((s.litres - 3) / 1.5, 0, 1); low.lowpass(3500, 0.6, SR); high.set(400);
            cylinderLoad = each * 2 * s.compression / 8.8;
            const double pitch = clampd(std::pow(0.2 / s.inertia, 0.42) * std::sqrt(s.block[0] / 850), 0.6, 1.4);
            compact = clampd(3 - s.litres, 0, 1);
            heavy = clampd((s.litres - 3) / 3, 0, 1);
            ratio *= 1 + 0.25 * compact; size *= 1 + 0.35 * compact; bike = s.mass < 450;           // a bike's sits in oil inside the engine case
            clatter = s.startClatter; ratio *= 1 - 0.38 * clatter; size *= 1 + 1.2 * clatter;
            rod.bandpass(1530, 40, SR); airHp.set(1100); airLp.lowpass(6000, 0.7, SR);
            shell.bandpass(330 * pitch, 4, SR);
            mount.bandpass(480 * pitch, 5, SR);
            head.bandpass(1500 * pitch, 2, SR);
            sprag = s.spragStart;
            block.bandpass(550 * pitch, 9, SR);
            bell.bandpass(1110 * pitch, sprag ? 5 : 8, SR);
            cover.bandpass((sprag ? 2100 : 2600) * pitch, 3, SR);
            active = true;
        }
        double step(const EngineSpec& s, double omega, double cold, bool key) {
            if (!active) {
                if (!key) return 0;
                engage(s, cold);
            }
            const double prev = time;
            time += DT;
            if (prev == 0) impact = 0.63;
            if (prev < 0.018 && time >= 0.018) impact = 1.75;
            const bool on = key && time >= 0.038;
            if (powered && !on) release = 0.037;
            if (!key) coastGain -= coastGain * s.starterDecay * DT;
            if (release > 0 && (release -= DT) <= 0) impact = 0.14;
            powered = on;

            // Winding inductance, battery and cable resistance, back EMF.
            const double k = 0.011 * (0.8 + 0.2 * initialCold) * clampd(current / (40 + current) + 0.16, 0.20, 1.0);
            const double voltage = 12.6 - current * (0.006 + cold * 0.009);
            current = std::max(0.0, current + ((on ? voltage - k * w : 0) - 0.014 * current) * DT / 0.000032);
            const double slip = w / ratio - omega;
            const double free = (on || release > 0) ? clampd(-slip / 30, 0, 1) : 0;
            overrun += (free - overrun) * DT * 250;
            twist = on ? std::max(-0.002, twist + slip * DT) : -0.002;
            if (twist > 0 && load == 0 && slip > 0) tap = (time < 0.1 ? 0.83 - 0.65 * compact - 0.45 * heavy : 0.83) * std::min(2.5, slip);
            if (clatter > 0 && twist > 0 && load == 0 && time > 0.06) chunk = 1;
            load = twist > 0 ? std::max(0.0, 36000 * twist + 36 * slip) : 0;
            const double drag = 0.00028 * w + 0.045;
            w = std::max(0.0, w + (k * current - drag - load / (0.84 * ratio * size)) * DT / (0.000123 * (1 + 0.8 * compact)));
            turns += omega * DT / (2 * PI);
            if (!key && w == 0 && impact < 1e-6) active = false;
            return load;
        }
        // Short contact pulse per tooth, with a different strength on each pass.
        struct Teeth {
            double phase = 0, depth = 1, pace = 1;
            double run(double hz, Rng& rng, double worn) {
                phase += hz * pace * DT;
                if (phase >= 1) { phase -= 1; depth = 1 + 0.48 * rng.bi(); if (worn > 0) pace = 1 + 0.3 * worn * rng.bi(); }
                // Entry and exit of a tooth pair.
                const double edge = std::fabs(phase - 0.5);
                return depth * (std::max(0.0, 1 - 13 * edge) +
                                0.35 * std::max(0.0, 1 - 16 * (0.5 - edge))) - 0.099;
            }
        } fly, reduction;

        double sound(double omega, Rng& rng, double gearLevel) {
            if (!active) return 0;
            const double tooth = fly.run(omega * ring / (2 * PI), rng, worn);
            const double gear = gearLevel * reduction.run(w * armature / (2 * PI), rng, worn);
            const double strain = load / (100 * size);
            force += (strain - force) * DT * (force < strain ? 1100 : 125 - 80 * heavy);
            const double rolling = w / 1200;
            tap -= tap * DT * 310; knock += (tap - knock) * DT * 1500;           // the slack closes with a knock, not a click
            impact -= impact * DT * 71; blow += (impact - blow) * DT * 1500;
            const double grain = rng.bi() + 0.42;
            if (sprag) {
                // Permanently meshed gears. The one-way clutch takes up the slack.
                const double strike = rng.bi(), brush = rolling * rng.bi();
                const double rub = rng.bi() * (0.20 + std::fabs(tooth) + std::fabs(gear));
                const double reductionRub = rng.bi() * std::fabs(gear);
                const double scrape = reductionRub + rng.bi() * std::fabs(tooth);
                const double contact = std::min(blow, 0.55) * (strike + 0.15);
                const double hit = contact + 0.5 * knock * grain;
                const double pull = 0.85 * force + current / 650;
                const double drive = pull * (0.8 * tooth + 0.5 * gear + 0.4 * rub + 0.15 * scrape + 0.08 * brush);
                const double caseIn = drive + hit;
                return 0.050 * (2.1 * block.run(caseIn) + 2.7 * bell.run(caseIn)
                              + 2.1 * cover.run(caseIn + 0.35 * pull * scrape)
                              + shell.run(drive + 4 * hit) + 0.10 * contact + 0.04 * drive);
            }
            const double mesh = 1.05 * blow * (1 - (bike ? 0.93 : 0.84) * compact + 2.2 * heavy + 0.8 * clatter) * (rng.bi() + 0.15);
            const double hit = mesh + (0.6 - 0.5 * compact) * knock * grain;
            const double brush = rolling * rng.bi() * (1 - 0.65 * clatter);
            const double grip = 1 - 0.92 * clatter;                         // less grind, more clatter
            if (clatter > 0) { chunk -= chunk * DT * 14; rap += (chunk * chunk - rap) * DT * 450; }
            const double loose = clatter > 0 ? 2.4 * clatter * rap * rng.bi() * (0.4 + 0.6 * std::fabs(tooth)) : 0;
            const double rub = rng.bi() * (0.20 + std::fabs(tooth) + std::fabs(gear));
            const double x = loose + grip * force * (0.52 * tooth + 0.69 * rub) + 0.15 * brush
                           + (0.29 * force + current / 4500 + 0.06 * rolling) * gear
                           + overrun * (0.13 * tooth + 0.13 * rub);
            const double y = (2.8 - 2 * compact + 2.5 * clatter) * block.run(x + hit)
                           + (2.3 + 5 * compact * grip) * bell.run(x + hit)
                           + (1 + 1.8 * heavy - 0.5 * compact + 1.5 * clatter) * cover.run(x + hit - 0.5 * mesh);
            const double whir = worn > 0 ? low.run(high.hp(rng.bi())) * worn * (0.6 * rolling + 0.4 * force) : 0;
            // Small starters sing: gear whine that follows the motor, air noise and a ringing housing.
            double small = 0;
            if (compact > 0) {
                wander += (rng.bi() - wander) * DT * 60;
                song += w * armature / (2 * PI) * (bike ? 0.364 : 0.535) * (1 + 0.025 * wander) * DT; song -= std::floor(song);
                const double a = 2 * PI * song, amp = (0.10 + force) * smooth01((w - 300) / 500);
                const double tone = amp * (0.45 * std::sin(2 * a) + 0.08 * std::sin(3 * a + 1) + 0.35 * std::sin(4 * a + 2));
                const double air = airLp.run(airHp.hp(rng.bi())) * (0.4 * rolling + force);
                small = gearLevel * compact * (1 - 0.65 * clatter) * (tone + 0.8 * air + 3 * rod.run(tone + air));
            }
            const double soft = 1 - (0.6 * compact + 0.60 * heavy) * (1 - smooth01((time - 0.03) / 0.10));       // small starters take up the load gently
            return 0.050 * soft * (y + 1.0 * shell.run(x + 1.5 * hit) + mesh * 0.10 + (0.09 + (bike ? -0.05 : 0.79) * compact) * x + whir + small);
        }
    } drive;

    // Kick start: a boot lands on the lever, takes up the slack, then a ratchet bites and spins the crank.
    struct KickStart {
        bool fired = false;
        double time = 0, turns = 0, push = 0, thump = 0, clack = 0, knock = 0, hit = 0, mesh = 0;
        int stage = 0;                                                      // 0 rest, 1 slack, 2 pushing, 3 at the stop, 4 back up
        Biquad lever, gears, casing; OnePole soft;
        void engage(const EngineSpec& s) {
            *this = KickStart{};
            const double pitch = std::sqrt(s.block[0] / 1300);
            lever.bandpass(260 * pitch, 2, SR); casing.bandpass(900 * pitch, 1.2, SR); gears.bandpass(2500 * pitch, 1, SR); soft.set(7000);
        }
        double step(double omega, double cold, bool on) {
            if (!on) { stage = 0; time = push = 0; return 0; }
            if (stage == 0) { stage = 1; time = turns = 0; thump = 1; }
            time += DT;
            if (stage == 1 && time > 0.070) { stage = 2; clack = 1; }
            if (stage == 2 && (turns > 2.4 || time > 0.30)) { stage = 3; time = 0; thump = 0.3; clack = 0.10; }      // the lever hits its stop
            if (stage == 3 && time > 0.075) { stage = 4; clack = 0.07; thump = 0.15; }                               // and springs back
            push += ((stage == 2 ? clampd(1.15 - omega / (125 - 25 * cold), 0, 1) : 0) - push) * DT * 300;
            if (stage == 2) turns += omega * DT / (2 * PI);
            return 24 * push;                                               // Nm at the crank
        }
        double sound(Rng& rng) {
            thump -= thump * DT * 90;  knock += (thump - knock) * DT * 900;
            clack -= clack * DT * 330; hit += (clack - hit) * DT * 5000;
            mesh += ((stage == 2 ? 0.3 + 0.7 * push : stage == 3 ? 0.25 : 0) - mesh) * DT * 100;
            if (knock < 1e-6 && hit < 1e-6 && mesh < 1e-6) return 0;
            const double n = rng.bi(), low = lever.run(knock * (0.6 + n)), x = hit * (0.4 + n) + 0.065 * mesh * n;
            return soft.lp(KNOCK * low + CLACK * (casing.run(x) + 1.2 * gears.run(x) + 0.25 * x));
        }
        static constexpr double KNOCK = 0.30, CLACK = 0.045;
    } boot;

    // The simpler starters, fitted to the engine. Wait: extra seconds of cold cranking. Pitch: how
    // bright the gears are. Lug: how much each compression slows it. Kick: no motor, a boot on a lever.
    struct Starter { double turn = 1, wait = 0.35, pitch = 1, lug = 0.6; bool kick = false; double teeth = 130, tone = 0.4; };
    Starter motor;
    static constexpr double KICK = 1.65;                                   // seconds from one kick to the next
    Starter pickStarter() const {
        Starter m;
        if (spec.reductionStart) { m.kick = spec.kind == Kind::TwoStroke; return m; }
        const double each = spec.litres / static_cast<double>(spec.cyl.size());
        if (spec.flap)                           m.wait = 0;
        else if (spec.propeller)                 m = {0.42, 1.00, 1.15};                   // inertia starter, very slow
        else if (spec.diesel && spec.litres > 6) m = {0.72, 0.55, 1.20, 0.3};              // big geared starter
        else {
            if (spec.mass < 450)                 m = {1.20, 0.05, 1.20};                   // motorbike
            // High compression and big cylinders are harder to turn.
            m.turn *= clampd(1 - 0.022 * (spec.compression - 10) - 0.25 * (each - 0.55), 0.78, 1.15);
        }
        // A bigger engine has more flywheel teeth, and it rings lower, like the rest of its block.
        m.teeth = clampd(110 + 9.5 * spec.litres, 110, 176);
        m.pitch = clampd(m.pitch * std::pow(3 / spec.litres, 0.30) * std::sqrt(spec.block[0] / 850)
                         * clampd(std::pow(0.05 * spec.litres / spec.inertia, 0.35), 0.8, 1.25), 0.60, 1.75);
        // Lightly loaded teeth whine, heavily loaded ones grind.
        m.tone = clampd(2.4 / (each * spec.compression), 0.2, 0.9);
        return m;
    }
    bool cranking() const { return starter > 0 && (!motor.kick || std::fmod(kickT, KICK) < 0.40); }
    // The starter pinion grinds on the flywheel teeth. Each tooth hits a little differently, and
    // the motor strains into every compression, then runs on until the next one.
    double starterSound() {
        if (spec.reductionStart) {
            const double gain = spec.fadeCrank ? 1 - smooth01((rpm() / spec.idle - 0.35) / 0.45) : 1;
            return cranked = spec.startLoud * (motor.kick ? boot.sound(grit) : gain * drive.coastGain * drive.sound(omega, grit, spec.starterGear));
        }
        const bool on = cranking() && !spec.flap;
        if (on && grind < 1e-3) { thud = 1; pullAvg = 45 * motor.turn; }                                 // the pinion slams into mesh
        grind += ((on ? 1 : 0) - grind) * DT * (on ? 40 : 25);
        if (grind < 1e-3) return 0;
        const double pull = std::max(0.0, starterFree() - omega);
        pullAvg += (pull - pullAvg) * DT * 5;
        const double wobble = 1 + 0.22 * std::cos(thetaDeg * PI / 180);     // the flywheel never runs quite true
        const double strain = clampd(1 - motor.lug + motor.lug * pull / (pullAvg + 0.3), 0.3, 1.6) * wobble;
        phTooth += omega * motor.teeth / (2 * PI) * DT;
        if (phTooth >= 1) { phTooth -= 1; tooth = 0.45 + 0.8 * grit.uni(); }
        tooth -= tooth * DT * 1100;
        thud -= thud * DT * 45;
        const double x = cogLp.lp((tooth * (motor.tone + grit.bi()) + 0.55 * grit.bi()) * strain + 0.15 * thud * grit.bi());
        const double y = cog[0].run(x) + cog[1].run(x) * 0.9 + cog[2].run(x) * 0.7;
        return grind * 0.46 * y;
    }
    double starterFree() const { return motor.turn * (33.75 - 10.5 * cold); }           // rad/s, slower when cold
    double roadSound() {
        if (muteExtras || spec.propeller) return 0;
        const double n = rng.bi(), sp = vel / 40;
        wind = windHp.hp(windLp.lp(n)) * (0.2 + 0.75 * loose) * sp * sp;
        double y = roadLp.lp(n) * (0.6 + 2.4 * loose) * std::min(1.5, sp) + wind;
        // Tyres past their grip: scrub plus a wavering squeal.
        const double over = clampd((std::fabs(slip) - 0.16) * 4, 0, 1) * clampd(std::fabs(wheel - vel) / 2.0, 0, 1);
        sqEnv += (over - sqEnv) * DT * (over > sqEnv ? 25 : 12);
        if (sqEnv > 0.002) y += sqEnv * ((sq1.run(n) * 17.0 + sq2.run(n) * 9.0) * spec.squeal + scrubLp.lp(n) * 1.3);
        return y;
    }

    // ---- turbo, blow-off valve, supercharger, propeller ----------------------------------------
    double blowerSound() {
        if (muteExtras || spec.blown == Blown::None) return 0;
        wob += 0.0006 * (rng.bi() - wob);
        double y = 0;
        if (spec.blown == Blown::Turbo) {
            const double rps = (250 + 2150 * turbo) / std::sqrt(spec.spool);      // turbo shaft speed
            phTurbo += rps * (1 + 0.05 * wob) * DT; phTurbo -= std::floor(phTurbo);
            const double lvl = std::pow(turbo, 1.6) * (0.35 + 0.65 * thr);
            y += (std::sin(2 * PI * phTurbo) * 0.55 + 0.30 * std::sin(4 * PI * phTurbo)) * lvl * 0.075 * spec.whistle;
            y += whLp.lp(rng.bi()) * lvl * turbo * 0.045 * spec.whistle * spec.turboHiss;   // compressor rush
            if (bovT > 0) {
                bovT -= DT;
                double nz = bovLp.lp(rng.bi()); nz = bovHp.hp(nz);
                if (spec.bov == Valve::BlowOff) {
                    const double t = 0.55 - bovT;
                    y += nz * bovAmp * std::exp(-t * 8.5) * (1 - std::exp(-t * 220)) * 0.95;
                } else {                                                            // compressor surge: "stu-tu-tu"
                    const double t = 0.95 - bovT;
                    bovPhase += (27 - 15 * t) * DT; bovPhase -= std::floor(bovPhase);
                    const double chop = std::exp(-bovPhase * 5.5) * (1 - std::exp(-bovPhase * 60));
                    y += nz * bovAmp * chop * std::exp(-t * 2.6) * 1.5;
                    y += std::sin(2 * PI * phTurbo * 0.5) * chop * bovAmp * std::exp(-t * 3) * 0.10;
                }
            }
        } else {
            // Meshing rotors: pitch locked to the crank, loudness follows boost.
            phBlower += omega / (2 * PI) * 2.15 * 6 * (1 + 0.004 * wob) * DT; phBlower -= std::floor(phBlower);
            const double p = 2 * PI * phBlower;
            const double lvl = (0.10 + 0.9 * boost / (spec.boostBar * 1e5)) * clampd(rpm() / spec.redline * 1.5, 0, 1);
            y += (std::sin(p) + 0.55 * std::sin(2 * p + 0.7) + 0.32 * std::sin(3 * p + 1.9) + 0.15 * std::sin(4 * p)) * lvl * 0.13 * spec.whistle;
        }
        return y;
    }
    double propSound() {
        if (muteExtras) return 0;
        const double n = rpm() / spec.redline;
        phProp += omega / (2 * PI) * spec.propGear * spec.propBlades * DT;
        if (phProp >= 1) { phProp -= std::floor(phProp); wob = 0.18 * rng.bi(); }
        const double w = 0.11 - 0.05 * clampd(n, 0, 1);                              // sharper near sonic tips
        const double x = (phProp - 0.5) / w, bump = -x * std::exp(-0.5 * x * x);
        const double swish = propHp.hp(propLp.lp(rng.bi())) * (0.35 + 1.4 * std::exp(-0.5 * x * x));
        return (bump * (1 + wob) + swish * 1.6) * std::pow(clampd(n, 0, 1.1), 2.1) * spec.propLevel * 1.3;
    }
};

// =============================================================================
//  5. THE ENGINES       (add your own at the end of the list)
// =============================================================================

// Evenly or unevenly spaced firing: angles in crank degrees, one bank index per cylinder.
static std::vector<CylSpec> layout(const std::vector<double>& deg, const std::vector<int>& bank,
                                   const std::vector<double>& headerLen) {
    std::vector<CylSpec> v;
    for (size_t i = 0; i < deg.size(); ++i)
        v.push_back({deg[i], bank[i % bank.size()], headerLen[i % headerLen.size()], -1});
    return v;
}
static std::vector<double> even(int n, double cycle = 720) {
    std::vector<double> d;
    for (int i = 0; i < n; ++i) d.push_back(i * cycle / n);
    return d;
}

[[maybe_unused]] static std::vector<EngineSpec> makeEngines() {
    std::vector<EngineSpec> list;
    auto add = [&](const std::string& name, const std::string& blurb, const std::function<void(EngineSpec&)>& f) {
        EngineSpec s; s.name = name; s.blurb = blurb; f(s); list.push_back(s);
    };

    add("Muscle V8", "6.2 L cross-plane, X-pipe, street mufflers", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 350; s.startFlare = 1.8; s.startBypass = 1; s.bypassRev = 0.4; s.bypassHold = 1.6; s.bypassClose = 1.5;
        // Firing order 1-8-4-3-6-5-7-2: each bank fires unevenly, and that is the burble.
        s.cyl = layout(even(8), {0, 1, 1, 0, 1, 0, 0, 1}, {0.62, 0.78, 0.55, 0.85, 0.70, 0.60, 0.90, 0.66});
        s.litres = 6.2; s.boreStroke = 1.12; s.idle = 680; s.redline = 6600; s.inertia = 0.38;
        s.evo = 118; s.evc = 384; s.ivo = 338; s.ivc = 598; s.burnVar = 0.05;
        s.headerDia = 0.046;
        s.exhaust = {{1.3, 0.070, 8000, 0.97}, {0.9, 0.068, 7000, 0.97}, {0.50, 0.150, 2600, 0.93}, {0.75, 0.066, 7000, 0.97}};
        s.crossAfter = 0; s.crossMix = 0.45; s.crackle = 0.35; s.steep = 0.9;
        s.mass = 1700; s.vmax = 285; s.gears = 6; s.inLevel = 0.30;
        s.grip = 0.80;
    });

    add("Grand Tourer V12", "6.5 L, silky, six cylinders per side", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 350; s.startFlare = 1.3; s.startBypass = 0.3;
        s.cyl = layout(even(12), {0, 1}, {0.575, 0.580, 0.586, 0.572, 0.588, 0.581, 0.577, 0.585, 0.583, 0.574, 0.590, 0.579});
        s.litres = 6.5; s.boreStroke = 1.2; s.compression = 12; s.idle = 850; s.redline = 8500; s.inertia = 0.24;
        s.breath = 1.15; s.evo = 124; s.evc = 378; s.ivo = 344; s.ivc = 596;
        s.headerDia = 0.042;
        s.exhaust = {{1.1, 0.066, 10000, 0.98}, {0.40, 0.130, 4500, 0.94}, {0.55, 0.060, 10000, 0.98}};
        s.crossAfter = 0; s.crossMix = 0.2; s.steep = 1.1; s.crackle = 0.4;
        s.inLevel = 0.45; s.mass = 1600; s.vmax = 340; s.gears = 7; s.shiftTime = 0.10;
        s.grip = 0.95; s.pedalTime = 0.17;
    });

    add("Grand Prix V10", "3.0 L race engine, 18,500 rpm", [](EngineSpec& s) {
        s.reductionStart = true; s.startLoud = 4.8; s.caseLevel = 0.25;
        s.cyl = layout(even(10), {0, 1}, {0.420, 0.421, 0.422, 0.419, 0.420, 0.422, 0.421, 0.419, 0.422, 0.420});
        s.litres = 3.0; s.boreStroke = 2.3; s.compression = 13; s.rodRatio = 2.6; s.idle = 4200; s.redline = 18500; s.inertia = 0.036;
        s.breath = 1.35; s.evo = 112; s.evc = 396; s.ivo = 324; s.ivc = 612; s.burnVar = 0.05; s.burnDur = 60; s.friction = 1.7;
        s.headerDia = 0.050;
        s.exhaust = {{0.22, 0.074, 18000, 0.99}, {0.18, 0.078, 18000, 0.99}};
        s.steep = 1.4; s.exNoise = 0.8; s.crackle = 0.5; s.runnerLen = 0.13; s.plenum = 9; s.ductLen = 0.25;
        s.inLevel = 0.40; s.mechLevel = 0.14; s.gearWhine = 0.9; s.mass = 620; s.vmax = 350; s.gears = 7; s.spread = 3.1; s.shiftTime = 0.045;
        s.block = {{1400, 2900, 5200}};
        s.grip = 1.60; s.pedalTime = 0.12;
    });

    add("Aventador SVJ V12", "6.5 L, Gintani-style exhaust, 8700 rpm", [](EngineSpec& s) {
        s.reductionStart = true; s.startOpen = 1; s.startFast = 350; s.startFlare = 1.4;
        s.startBypass = 0.55; s.startLoud = 1.7;
        s.cyl = layout(even(12), {0, 1}, {0.40});
        s.litres = 6.498; s.boreStroke = 95.0 / 76.4; s.compression = 11.8;
        s.idle = 900; s.redline = 8700; s.inertia = 0.18;
        s.breath = 1.5; s.ivo = 352; s.friction = 0.72; s.burnDur = 56;
        s.headerDia = 0.045;
        s.exhaust = {{0.66, 0.070, 14000, 0.99}, {0.24, 0.076, 14000, 0.99}};
        s.crossAfter = 0; s.crossMix = 0.45; s.steep = 1.3; s.topRasp = 0.45;
        s.deep = 1.3; s.bare = 0.65; s.crackle = 0.72;
        s.runnerLen = 0.25; s.plenum = 6; s.inLevel = 0.38;
        s.mass = 1525; s.vmax = 362; s.gears = 7; s.spread = 4.63; s.shiftTime = 0.08;
        s.grip = 1.15; s.pedalTime = 0.10;
    });

    add("Yamaha R1", "998 cc crossplane four, 13,750 rpm", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.10; s.starterDecay = 20; s.startOpen = 1;
        s.spragStart = true; s.startLoud = 1.1; s.startHiss = 0.25; s.fadeCrank = true;
        // 2009 YZF-R1, 1-3-2-4: 270, 180, 90, 180 degrees.
        s.cyl = layout({0, 270, 450, 540}, {0}, {0.51, 0.42, 0.46, 0.54});
        s.litres = 0.998; s.boreStroke = 78 / 52.2; s.compression = 12.7; s.rodRatio = 2;
        s.idle = 1200; s.redline = 13750; s.inertia = 0.031;
        s.breath = 1.3; s.evo = 120; s.evc = 382; s.ivo = 338; s.ivc = 602; s.friction = 1.25; s.burnVar = 0.125; s.topVar = 1.3;
        s.headerDia = 0.037;
        s.exhaust = {{0.55, 0.051, 11000, 0.98}, {0.38, 0.106, 4600, 0.955}, {0.16, 0.052, 7700, 0.98}};
        s.steep = 1.1; s.topRasp = 0.10; s.airHz = 7200; s.idleEdge = 4.1; s.deep = 0.14;
        s.exNoise = 0.6; s.idleHiss = 0.03; s.intakeHiss = 0.5; s.crackle = 0.08; s.catalyst = 0.8; s.brakeCrackle = 0;
        s.runnerLen = 0.17; s.plenum = 2.8; s.ductLen = 0.36; s.inLevel = 0.25; s.mechLevel = 0.13;
        s.block = {{950, 2200, 3900}};
        s.mass = 281; s.vmax = 313; s.spread = 2.6; s.shiftTime = 0.12; s.grip = 1; s.squeal = 0.7; s.pedalTime = 0.13;
    });

    add("4-Rotor Wankel", "2.6 L peripheral port, 9500 rpm Le Mans scream", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.5; s.coldTurns = 0.6; s.startLoud = 3.6;
        s.kind = Kind::Rotary;
        // Four rotors, 90 degrees apart; each rotor's three faces share one exhaust port.
        static constexpr double hdrLen[4] = {0.58, 0.61, 0.60, 0.59};
        for (int r = 0; r < 4; ++r) for (int f = 0; f < 3; ++f)
            s.cyl.push_back({r * 90.0 + f * 360.0, 0, hdrLen[r], r});
        std::sort(s.cyl.begin(), s.cyl.end(), [](const CylSpec& a, const CylSpec& b) { return a.header < b.header; });
        s.litres = 2.6; s.compression = 10.0; s.idle = 1400; s.redline = 9500; s.inertia = 0.14; s.breath = 1.25;
        s.evo = 110; s.evc = 382; s.ivo = 336; s.ivc = 594; s.burnVar = 0.05; s.burnDur = 58;
        s.headerDia = 0.048;
        s.exhaust = {{1.5, 0.075, 13000, 0.99}, {0.25, 0.105, 8000, 0.97}, {0.25, 0.075, 13000, 0.99}};
        s.steep = 1.35; s.crackle = 0.85; s.exNoise = 1.3;
        s.runnerLen = 0.24; s.plenum = 4.0; s.ductLen = 0.35;
        s.inLevel = 0.55; s.mechLevel = 0.10; s.gearWhine = 0.25;
        s.mass = 850; s.vmax = 340; s.gears = 5; s.spread = 3.6; s.shiftTime = 0.09;
        s.grip = 1.35; s.pedalTime = 0.12;
    });

    add("Fighter-plane V12", "27 L supercharged, twelve open stub exhausts", [](EngineSpec& s) {
        // Every cylinder exhales through its own short stack: twelve separate "banks".
        s.cyl = layout(even(12), {0, 11, 4, 7, 2, 9, 5, 6, 1, 10, 3, 8},
                       {0.22, 0.14, 0.19, 0.12, 0.17, 0.24, 0.15, 0.21, 0.13, 0.23, 0.16, 0.20});
        s.litres = 27; s.boreStroke = 0.9; s.compression = 6.0; s.idle = 600; s.redline = 3000; s.inertia = 8;
        s.evo = 109; s.evc = 388; s.ivo = 333; s.ivc = 598; s.burnVar = 0.70; s.burnDur = 58;
        s.headerDia = 0.062;
        s.exhaust = {{0.14, 0.078, 11000, 0.95}};
        s.steep = 1.65; s.crackle = 0.15; s.exNoise = 0.1; s.airHz = 3800; s.deep = 0.25;
        s.stackSpacing = 0.09; s.intakeHiss = 0.25; s.plenum = 14; s.runnerLen = 0.4;
        s.blown = Blown::Roots; s.boostBar = 0.6; s.whistle = 0;
        s.inLevel = 0.09; s.mechLevel = 0.045; s.propeller = true; s.propGear = 0.477; s.propBlades = 4; s.propLevel = 0.5;
        s.block = {{600, 1300, 2600}};
        s.pedalTime = 0.8;
    });

    add("Challenge V8", "3.6 L flat-plane V8, straight pipes with an X-pipe", [](EngineSpec& s) {
        s.reductionStart = true; s.startOpen = 1; s.startFlare = 0.9;
        // 1-8-3-6-4-5-2-7, alternating banks every 90 degrees.
        s.cyl = layout(even(8), {0, 1}, {0.56});
        s.litres = 3.586; s.boreStroke = 85.0 / 79; s.compression = 11;
        s.idle = 1050; s.redline = 8500; s.inertia = 0.12;
        s.breath = 1.25; s.evo = 120; s.evc = 382; s.ivo = 338; s.ivc = 602;
        s.exhaust = {{0.84, 0.060, 13000, 0.99}, {0.46, 0.060, 13000, 0.99}};
        s.crossAfter = 0; s.crossMix = 0.48; s.steep = 1.28; s.crackle = 0.65;
        s.runnerLen = 0.22; s.inLevel = 0.38;
        s.mass = 1170; s.vmax = 295; s.spread = 4.0; s.shiftTime = 0.15;
        s.grip = 1.1; s.pedalTime = 0.13;
    });

    add("Nissan 350Z", "3.5 L VQ35HR V6, dual exhaust, pops on lift-off", [](EngineSpec& s) {
        s.reductionStart = true; s.startOpen = 1; s.startFlare = 0.9; s.caseLevel = 0.25;
        s.cyl = layout(even(6), {0, 1}, {0.55});
        s.litres = 3.498; s.boreStroke = 95.5 / 81.4; s.compression = 10.6;
        s.idle = 750; s.redline = 7500; s.inertia = 0.38;
        s.breath = 1.15; s.evo = 122; s.evc = 380; s.ivo = 342; s.ivc = 598;
        s.headerDia = 0.044;
        s.exhaust = {{1.10, 0.064, 12000, 0.98}, {1.12, 0.076, 11000, 0.98}, {0.23, 0.110, 9500, 0.97}};
        s.crossAfter = 0; s.crossMix = 0.47; s.steep = 1.24; s.deep = 0.75; s.crackle = 1;
        s.runnerLen = 0.26; s.inLevel = 0.38;
        s.mass = 1520; s.vmax = 250; s.shiftTime = 0.20; s.grip = 0.8;
    });

    add("Turbo Straight-six", "3.0 L big single turbo, blow-off valve", [](EngineSpec& s) {
        s.cyl = layout(even(6), {0}, {0.45, 0.42, 0.50, 0.44, 0.52, 0.47});
        s.reductionStart = true; s.coldTurns = 2; s.startFast = 0; s.startFlare = 0.40; s.startLoud = 3.2;
        s.litres = 3.0; s.boreStroke = 1.0; s.compression = 8.8; s.idle = 820; s.redline = 7800; s.inertia = 0.2;
        s.headerDia = 0.044;
        s.exhaust = {{0.18, 0.055, 3500, 0.82}, {1.8, 0.089, 7000, 0.97}, {0.45, 0.170, 3000, 0.94}, {0.55, 0.089, 8000, 0.97}};
        s.steep = 1.0; s.crackle = 0.7; s.exNoise = 1.2;
        s.blown = Blown::Turbo; s.boostBar = 1.4; s.spool = 1.35; s.bov = Valve::BlowOff; s.whistle = 1.2;
        s.inLevel = 0.40; s.mass = 1550; s.vmax = 300; s.gears = 6;
        s.grip = 0.85;
    });

    add("Cosworth GMA V12", "4.0 L, 12,100 rpm, the Gordon Murray T.50", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 350; s.startFlare = 1.2; s.startBypass = 0.15; s.startLoud = 3.2;
        // Real bore, stroke and compression. Valve timing and pipes are tuned to pull all the way to the limiter.
        s.cyl = layout(even(12), {0, 1}, {0.433, 0.436, 0.439, 0.431, 0.435, 0.438, 0.432, 0.437, 0.434, 0.440, 0.433, 0.436});
        s.litres = 3.994; s.boreStroke = 1.277; s.compression = 14; s.idle = 1050; s.redline = 12100; s.inertia = 0.105;
        s.breath = 1.55; s.evo = 127; s.evc = 374; s.ivo = 356; s.ivc = 590; s.friction = 0.65; s.burnDur = 56; s.burnVar = 0.02;
        s.headerDia = 0.045;
        s.exhaust = {{0.39, 0.068, 13000, 0.98}, {0.30, 0.110, 6500, 0.96}, {0.35, 0.060, 13000, 0.98}};
        s.steep = 1.12; s.catalyst = 1;
        s.runnerLen = 0.26; s.plenum = 7; s.ductLen = 0.45; s.inLevel = 0.55; s.mechLevel = 0.16; s.gearWhine = 0.25;
        s.block = {{1100, 2400, 4400}};
        s.mass = 997; s.vmax = 364; s.gears = 6; s.spread = 3.9; s.shiftTime = 0.16;
        s.grip = 1.10; s.pedalTime = 0.10;
    });

    add("Aprilia RSV4", "999 cc, 65 degree V4, 14,200 rpm", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.10; s.starterDecay = 20; s.startOpen = 1;
        s.spragStart = true; s.startLoud = 1.1; s.startHiss = 0.25; s.fadeCrank = true;
        // 2017 RR/RF, 1-3-2-4: rear pair, then front pair.
        s.cyl = layout({0, 180, 425, 605}, {0, 0, 1, 1}, {0.32, 0.37, 0.53, 0.46});
        s.litres = 0.999; s.boreStroke = 78 / 52.26; s.compression = 13.5; s.rodRatio = 2;
        s.idle = 1500; s.redline = 14200; s.inertia = 0.024;
        s.breath = 1.35; s.evo = 116; s.evc = 388; s.ivo = 332; s.ivc = 608; s.friction = 1.3; s.burnVar = 0.105; s.topVar = 1.3;
        s.headerDia = 0.038;
        s.exhaust = {{0.42, 0.052, 13000, 0.98}, {0.48, 0.107, 6900, 0.955}, {0.105, 0.054, 13000, 0.99}};
        s.crossAfter = 0; s.crossMix = 0.62; s.steep = 1.0; s.topRasp = 0.08; s.airHz = 8800; s.idleEdge = 4.3; s.deep = 0.24;
        s.exNoise = 0.6; s.idleHiss = 0.03; s.intakeHiss = 0.5; s.crackle = 0.14; s.catalyst = 0.7; s.brakeCrackle = 0;
        s.runnerLen = 0.14; s.plenum = 2.4; s.ductLen = 0.28; s.inLevel = 0.32; s.mechLevel = 0.14;
        s.block = {{1100, 2600, 4600}};
        s.mass = 279; s.vmax = 326; s.spread = 2.6; s.shiftTime = 0.055; s.grip = 1; s.squeal = 0.7; s.pedalTime = 0.13;
    });

    add("Rally Five-cylinder", "2.2 L turbo, offbeat warble, flutter, bangs", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.6; s.startOpen = 1;
        s.caseLevel = 0.15; s.starterDecay = 20; s.startLoud = 1.65;
        s.cyl = layout(even(5), {0}, {0.40, 0.52, 0.46, 0.58, 0.43});
        s.litres = 2.2; s.boreStroke = 0.94; s.compression = 8.0; s.idle = 1050; s.redline = 8000; s.inertia = 0.11;
        s.evo = 116; s.evc = 386; s.ivo = 334; s.ivc = 600; s.burnVar = 0.07;
        s.headerDia = 0.044;
        s.exhaust = {{0.16, 0.055, 5000, 0.86}, {1.7, 0.080, 10000, 0.98}, {0.5, 0.076, 10000, 0.98}};
        s.steep = 1.25; s.crackle = 1.0; s.exNoise = 1.2;
        s.blown = Blown::Turbo; s.boostBar = 1.5; s.spool = 1.2; s.bov = Valve::Flutter; s.whistle = 1.2;
        s.inLevel = 0.45; s.gearWhine = 0.7; s.mass = 1150; s.vmax = 220; s.gears = 6; s.spread = 3.6; s.shiftTime = 0.12;
        s.grip = 0.95; s.squeal = 0.2; s.pedalTime = 0.14;
    });

    add("Supercharged V8", "6.6 L drag car, open headers, Roots blower", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 1.0;
        s.cyl = layout(even(8), {0, 1, 1, 0, 1, 0, 0, 1}, {0.75, 0.80, 0.70, 0.85, 0.78, 0.72, 0.88, 0.76});
        s.litres = 6.6; s.boreStroke = 1.15; s.compression = 8.8; s.idle = 950; s.redline = 7200; s.inertia = 0.42;
        s.evo = 108; s.evc = 392; s.ivo = 328; s.ivc = 604; s.burnVar = 0.09;
        s.headerDia = 0.052;
        s.exhaust = {{0.45, 0.089, 12000, 0.99}, {0.35, 0.089, 12000, 0.99}};
        s.steep = 1.25; s.exNoise = 1.3; s.crackle = 0.55; s.bare = 1;
        s.blown = Blown::Roots; s.boostBar = 0.8; s.inLevel = 0.5; s.whistle = 1.3;
        s.mass = 1450; s.vmax = 300; s.gears = 4; s.spread = 2.9; s.shiftTime = 0.16;
        s.grip = 1.30;                             // drag slicks
    });

    add("Fart Engine", "100 cc natural gas single, one loose valve, no muffler", [](EngineSpec& s) {
        s.kind = Kind::TwoStroke;
        s.cyl = layout({0}, {0}, {0.05});
        s.litres = 0.10; s.compression = 7; s.idle = 1500; s.redline = 8000; s.inertia = 0.006; s.friction = 1.5;
        s.breath = 1.6; s.evo = 86; s.ivo = 116; s.burnVar = 0.25; s.burnDur = 60; s.flap = true;
        s.headerDia = 0.040;
        s.exhaust = {{0.10, 0.034, 2600, 0.90}, {0.05, 0.045, 2600, 0.90}};
        s.crackle = 0.4;
        s.runnerLen = 0.12; s.plenum = 0.6; s.ductLen = 0.25; s.inLevel = 0; s.mechLevel = 0;
        s.mass = 80; s.vmax = 40; s.gears = 3; s.spread = 3.4; s.shiftTime = 0.15; s.grip = 0.70; s.squeal = 0; s.pedalTime = 0.10;
    });

    add("Flat-plane V8", "4.5 L exotic, 9000 rpm scream", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 350; s.startFlare = 1.3; s.startBypass = 0.5; s.startLoud = 2.8;
        s.cyl = layout(even(8), {0, 1}, {0.620, 0.624, 0.628, 0.618, 0.622, 0.630, 0.625, 0.619});
        s.litres = 4.5; s.boreStroke = 1.16; s.compression = 12.3; s.idle = 950; s.redline = 9000; s.inertia = 0.17;
        s.breath = 1.2; s.evo = 122; s.evc = 380; s.ivo = 340; s.ivc = 600;
        s.headerDia = 0.044;
        s.exhaust = {{0.85, 0.064, 11000, 0.98}, {0.30, 0.115, 5500, 0.95}, {0.45, 0.058, 11000, 0.98}};
        s.crossAfter = 0; s.crossMix = 0.25; s.steep = 1.15; s.crackle = 0.45;
        s.runnerLen = 0.24; s.inLevel = 0.42; s.mass = 1450; s.vmax = 325; s.gears = 7; s.shiftTime = 0.08;
        s.grip = 0.95; s.pedalTime = 0.16;
    });

    add("Exotic V10", "5.2 L, even-firing, two five-cylinder banks", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 350; s.startFlare = 1.4; s.startBypass = 0.5; s.startLoud = 2.8;
        s.cyl = layout(even(10), {0, 1}, {0.600, 0.606, 0.612, 0.597, 0.609, 0.603, 0.598, 0.614, 0.607, 0.601});
        s.litres = 5.2; s.boreStroke = 0.91; s.compression = 12.5; s.idle = 900; s.redline = 8700; s.inertia = 0.19;
        s.breath = 1.2; s.evo = 122; s.evc = 380; s.ivo = 342; s.ivc = 600;
        s.headerDia = 0.042;
        s.exhaust = {{1.0, 0.066, 10000, 0.98}, {0.35, 0.125, 4500, 0.94}, {0.5, 0.060, 10000, 0.98}};
        s.crossAfter = 0; s.crossMix = 0.35; s.steep = 1.1; s.crackle = 0.6;
        s.inLevel = 0.42; s.mass = 1500; s.vmax = 325; s.gears = 7; s.shiftTime = 0.08;
        s.grip = 1.15; s.pedalTime = 0.16;           // all-wheel drive
    });

    add("Air-cooled Flat-six", "3.6 L sports car, raspy, fan and valve clatter", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.9; s.startOpen = 1; s.startBypass = 0.3; s.startLoud = 3;
        s.cyl = layout(even(6), {0, 1}, {0.40, 0.44, 0.52, 0.42, 0.47, 0.50});
        s.litres = 3.6; s.boreStroke = 1.31; s.compression = 11.3; s.idle = 850; s.redline = 7600; s.inertia = 0.15;
        s.evo = 122; s.evc = 380; s.ivo = 342; s.ivc = 596; s.burnVar = 0.045;
        s.headerDia = 0.044;
        s.exhaust = {{0.55, 0.060, 9000, 0.97}, {0.32, 0.130, 3600, 0.93}, {0.35, 0.062, 9000, 0.97}};
        s.crossAfter = 1; s.crossMix = 0.6; s.steep = 1.1; s.crackle = 0.4;
        s.inLevel = 0.45; s.mechLevel = 0.30; s.mass = 1370; s.vmax = 300; s.gears = 6; s.shiftTime = 0.18;
        s.block = {{1100, 2400, 4300}};
        s.grip = 1.00;                             // engine over the driven wheels
    });

    add("Hot Hatch Four", "2.0 L naturally aspirated, 8400 rpm", [](EngineSpec& s) {
        s.reductionStart = true;
        s.cyl = layout(even(4), {0}, {0.60, 0.64, 0.62, 0.66});
        s.litres = 2.0; s.boreStroke = 1.0; s.compression = 11.5; s.idle = 850; s.redline = 8400; s.inertia = 0.105;
        s.breath = 1.15; s.evo = 124; s.evc = 378; s.ivo = 344; s.ivc = 598;
        s.headerDia = 0.042;
        s.exhaust = {{1.9, 0.060, 8000, 0.97}, {0.45, 0.150, 3000, 0.93}, {0.40, 0.056, 8000, 0.97}};
        s.steep = 1.0; s.crackle = 0.3; s.inLevel = 0.60; s.mass = 1250; s.vmax = 235; s.gears = 6;
        s.grip = 0.65;                             // front-wheel drive
    });

    add("Boxer Four Turbo", "2.5 L, unequal headers, that off-beat rumble", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.5; s.startOpen = 1;
        s.caseLevel = 0.04; s.starterDecay = 20; s.startLoud = 1.0;
        // One side's pulses travel almost a metre further before they reach the collector.
        s.cyl = layout(even(4), {0}, {0.50, 0.58, 1.35, 1.48});
        s.litres = 2.5; s.boreStroke = 1.26; s.compression = 8.4; s.idle = 780; s.redline = 6900; s.inertia = 0.165;
        s.burnVar = 0.06; s.headerDia = 0.044;
        s.exhaust = {{0.22, 0.055, 3500, 0.88}, {1.9, 0.076, 6500, 0.97}, {0.45, 0.165, 2600, 0.94}, {0.45, 0.076, 7000, 0.97}};
        s.steep = 0.9; s.crackle = 0.6;
        s.blown = Blown::Turbo; s.boostBar = 1.0; s.spool = 0.9; s.bov = Valve::BlowOff;
        s.inLevel = 0.32; s.mass = 1450; s.vmax = 250; s.gears = 6;
        s.grip = 1.05;                             // all-wheel drive
    });

    add("Twin-rotor Rotary", "1.3 L peripheral port, brapping idle", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.5; s.startOpen = 1; s.coldTurns = 0.6;
        s.kind = Kind::Rotary;
        // Two rotors, three faces each. All faces of a rotor share one exhaust port.
        for (int r = 0; r < 2; ++r) for (int f = 0; f < 3; ++f)
            s.cyl.push_back({r * 180.0 + f * 360.0, 0, r ? 0.62 : 0.56, r});
        std::sort(s.cyl.begin(), s.cyl.end(), [](const CylSpec& a, const CylSpec& b) { return a.header < b.header; });
        s.litres = 1.3; s.compression = 9.4; s.idle = 1150; s.redline = 9200; s.inertia = 0.082; s.breath = 1.1;
        s.evo = 112; s.evc = 380; s.ivo = 338; s.ivc = 592; s.burnVar = 0.08; s.burnDur = 66;
        s.headerDia = 0.050;
        s.exhaust = {{1.7, 0.070, 11000, 0.98}, {0.35, 0.120, 6000, 0.95}, {0.35, 0.070, 11000, 0.98}};
        s.steep = 1.4; s.crackle = 0.8; s.exNoise = 1.2; s.inLevel = 0.45; s.mechLevel = 0.08;
        s.mass = 1200; s.vmax = 260; s.gears = 5; s.spread = 3.6;
        s.grip = 0.85; s.pedalTime = 0.16;
    });

    add("2.0 TSI EA888", "2.0 L turbo hot hatch, quick spool, dual-clutch", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.4; s.startOpen = 1;
        s.caseLevel = 0.15; s.starterDecay = 20; s.startLoud = 0.65;
        // Fires 1-3-4-2. The manifold is cast into the head: 1+4 and 2+3 each share a port to the turbo.
        s.cyl = {{0, 0, 0.16, 0}, {180, 0, 0.12, 1}, {360, 0, 0.16, 0}, {540, 0, 0.12, 1}};
        s.litres = 2.0; s.boreStroke = 0.89; s.compression = 9.6; s.idle = 800; s.redline = 6800; s.inertia = 0.14;
        s.breath = 0.80; s.headerDia = 0.040;
        s.exhaust = {{0.15, 0.050, 3200, 0.85}, {1.9, 0.070, 6500, 0.97}, {0.45, 0.160, 2700, 0.94}, {0.50, 0.066, 7000, 0.97}};
        s.steep = 0.95; s.crackle = 0.5;
        s.blown = Blown::Turbo; s.boostBar = 0.9; s.spool = 0.65; s.bov = Valve::BlowOff; s.whistle = 1.1;
        s.inLevel = 0.40; s.mechLevel = 0.22;
        s.mass = 1450; s.vmax = 285; s.gears = 6; s.spread = 5.0; s.shiftTime = 0.08;    // tall top gear: tops out near 250 km/h
        s.grip = 0.65;                             // front-wheel drive
    });

        add("VQ35 Trumpet V6", "3.5 L V6, test pipes, Y-pipe, straight-piped", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 1.2; s.startOpen = 1; s.startLoud = 3; s.caseLevel = 0.25;
        // 60-degree V6, even-firing alternating banks; slightly uneven cast manifold runners
        s.cyl = layout(even(6), {0, 1}, {0.52, 0.56, 0.60, 0.54, 0.58, 0.62});
        s.litres = 3.5; s.boreStroke = 1.17; s.compression = 10.3; s.idle = 750; s.redline = 7100; s.inertia = 0.16;
        s.evo = 120; s.evc = 382; s.ivo = 340; s.ivc = 598; s.burnVar = 0.055;
        s.headerDia = 0.044;
        // Test pipes -> long unresonated single midpipe -> hollow megaphone tip
        s.exhaust = {{0.85, 0.060, 11000, 0.985}, {1.65, 0.076, 12000, 0.99}, {0.35, 0.105, 11000, 0.985}};
        s.crossAfter = 0; s.crossMix = 0.85;       // Y-pipe merge gives it the signature brassy honk
        s.steep = 1.45; s.exNoise = 1.3; s.crackle = 0.85;
        s.inLevel = 0.45;
        s.mass = 1520; s.vmax = 250; s.gears = 6; s.shiftTime = 0.20;
        s.grip = 0.72;                             // RWD, rear tires already cooked
    });

    add("2 AM Fart Can Civic", "1.6 L SOHC, cat-delete, eBay 4-inch coffee can", [](EngineSpec& s) {
        s.reductionStart = true; s.startFlare = 0.8; s.startOpen = 0.8;
        s.caseLevel = 0.15; s.starterDecay = 20; s.startLoud = 1.7;
        // Classic 1.6 L undersquare economy four with a cheap uneven manifold
        s.cyl = layout(even(4), {0}, {0.45, 0.52, 0.48, 0.55});
        s.litres = 1.6; s.boreStroke = 0.83; s.compression = 9.6; s.idle = 760; s.redline = 7200; s.inertia = 0.085;
        s.evo = 122; s.evc = 380; s.ivo = 342; s.ivc = 598; s.burnVar = 0.06;
        s.headerDia = 0.038;
        // Long straight midpipe (no resonator) -> hollow tin-can muffler -> 4-inch megaphone tip
        s.exhaust = {{2.2, 0.058, 12000, 0.985}, {0.42, 0.135, 9500, 0.98}, {0.18, 0.102, 14000, 0.99}};
        s.steep = 1.45; s.exNoise = 1.35; s.crackle = 0.75;
        s.inLevel = 0.55;                          // AutoZone cone filter sucking hot engine-bay air
        s.mass = 1080; s.vmax = 195; s.gears = 5; s.spread = 3.5; s.shiftTime = 0.25;
        s.grip = 0.60;                             // FWD on bald all-seasons
    });

    add("VW Type 1 Flat-four", "1.6 L air-cooled bus engine, putters and clatters", [](EngineSpec& s) {
        s.reductionStart = true; s.startFast = 250; s.startOpen = 1;
        s.caseLevel = 0.15; s.starterDecay = 20; s.startLoud = 1.1;
        // Fires 1-4-3-2. The front cylinders (1, 3) reach the muffler through the heat exchangers, the rear ones directly.
        s.cyl = layout(even(4), {0}, {0.85, 0.25, 0.88, 0.23});
        s.litres = 1.584; s.boreStroke = 1.24; s.compression = 7.5; s.rodRatio = 1.99; s.idle = 850; s.redline = 4800; s.inertia = 0.13;
        s.breath = 0.70; s.evo = 135.5; s.evc = 364; s.ivo = 352.5; s.ivc = 577; s.burnDur = 62;
        s.burnVar = 0.25;                          // one small carburettor feeds all four through long pipes
        s.friction = 1.8;                          // includes the cooling fan
        s.headerDia = 0.034;
        s.exhaust = {{0.50, 0.130, 2600, 0.93}, {0.22, 0.040, 8000, 0.97}};    // straight into the muffler, one tailpipe
        s.steep = 0.9; s.crackle = 0.12; s.runnerLen = 0.28; s.plenum = 0.6; s.ductLen = 0.25;
        s.inLevel = 0.30; s.mechLevel = 0.32; s.gearWhine = 0.3; s.plain = true;
        s.mass = 1350; s.vmax = 132; s.gears = 4; s.spread = 4.63; s.shiftTime = 0.40;    // tops out near 100 km/h
        s.block = {{950, 2100, 3900}};
        s.grip = 0.65;
    });

    add("1.9 TDI", "1.9 L pump-injector diesel, clatter and early boost", [](EngineSpec& s) {
        s.diesel = true;
        s.cyl = layout(even(4), {0}, {0.24, 0.20, 0.21, 0.25});    // fires 1-3-4-2 into a short log manifold
        s.litres = 1.9; s.boreStroke = 0.83; s.compression = 19; s.idle = 900; s.redline = 4700; s.inertia = 0.15;
        s.breath = 0.85; s.evo = 128; s.evc = 372; s.ivo = 348; s.ivc = 578; s.burnVar = 0.05;
        s.headerDia = 0.036;
        s.exhaust = {{0.15, 0.045, 2800, 0.84}, {1.9, 0.055, 5500, 0.97}, {0.50, 0.160, 2400, 0.93}, {0.60, 0.054, 6000, 0.97}};
        s.steep = 0.8; s.blown = Blown::Turbo; s.boostBar = 1.2; s.spool = 0.75; s.whistle = 1.4;
        s.inLevel = 0.32; s.mechLevel = 0.50; s.plain = true; s.pumpInjector = true;
        s.mass = 1350; s.vmax = 255; s.gears = 6; s.spread = 5.6; s.shiftTime = 0.25;    // long gears: tops out near 200 km/h
        s.block = {{800, 1750, 3300}};
        s.grip = 0.65;                             // front-wheel drive
    });

    add("Superbike Four", "1.0 L, 14,000 rpm, race can", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.10; s.starterDecay = 20; s.startOpen = 1;
        s.spragStart = true; s.startLoud = 1.1; s.startHiss = 0.25; s.fadeCrank = true;
        s.brakeCrackle = 0;
        s.cyl = layout(even(4), {0}, {0.355, 0.358, 0.354, 0.360});
        s.litres = 1.0; s.boreStroke = 1.55; s.compression = 13; s.rodRatio = 2.0; s.idle = 1300; s.redline = 14000; s.inertia = 0.023;
        s.breath = 1.3; s.evo = 118; s.evc = 386; s.ivo = 334; s.ivc = 606; s.friction = 1.4;
        s.headerDia = 0.036;
        s.exhaust = {{0.44, 0.052, 13000, 0.98}, {0.44, 0.107, 8800, 0.955}, {0.115, 0.054, 13000, 0.99}};
        s.steep = 1.25; s.topRasp = 0; s.airHz = 7800; s.idleHiss = 0.65; s.deep = 0.1; s.crackle = 0.45; s.runnerLen = 0.15; s.plenum = 2.2; s.ductLen = 0.3;
        s.inLevel = 0.45; s.mechLevel = 0.18; s.chatter = 0.03; s.mass = 270; s.vmax = 299; s.gears = 6; s.spread = 2.6; s.shiftTime = 0.055;
        s.block = {{1300, 2700, 4800}};
        s.grip = 1.00; s.squeal = 0.7; s.pedalTime = 0.13;
    });

    add("Street Triple", "765 cc inline three, growl low down, howl up top", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.04; s.starterDecay = 20; s.startOpen = 1;
        s.starterGear = 0.20; s.startLoud = 1.15; s.startHiss = 0.20; s.fadeCrank = true;
        // Fires every 240 degrees: 1.5 pulses per turn, between a twin's thump and a four's scream.
        s.cyl = layout(even(3), {0}, {0.360, 0.350, 0.365});
        s.litres = 0.765; s.boreStroke = 1.46; s.compression = 13.2; s.rodRatio = 1.9; s.idle = 1250; s.redline = 12600; s.inertia = 0.021;
        s.breath = 1.25; s.evo = 120; s.evc = 382; s.ivo = 338; s.ivc = 602; s.friction = 1.3; s.burnVar = 0.04; s.topVar = 0.5;
        s.headerDia = 0.038;
        s.exhaust = {{0.42, 0.050, 12000, 0.98}, {0.40, 0.105, 8000, 0.955}, {0.11, 0.050, 12000, 0.99}};
        s.steep = 1.2; s.airHz = 8200; s.idleHiss = 0.55; s.deep = 0.1; s.crackle = 0.5; s.runnerLen = 0.20; s.runnerLoss = 1; s.plenum = 1.8; s.ductLen = 0.3;
        s.inLevel = 0.50; s.mechLevel = 0.18; s.chatter = 0.015; s.gearWhine = 0.15;
        s.mass = 265; s.vmax = 250; s.gears = 6; s.spread = 2.7; s.shiftTime = 0.06;
        s.block = {{1150, 2400, 4400}};
        s.grip = 1.00; s.squeal = 0.7; s.pedalTime = 0.13;
    });

    add("Ducati Monster 900", "904 cc desmo L-twin, dry clutch rattle", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.04; s.starterDecay = 20; s.startOpen = 1; s.coldTurns = 2;
        s.spragStart = true; s.startLoud = 1.1; s.startHiss = 0.25; s.fadeCrank = true;
        // 1993-1999, carburettors. 92 x 68 mm, 90 degrees, one shared crankpin: firing gaps of 270 and 450 degrees.
        // Each cylinder has its own pipe and muffler, joined by a crossover under the engine.
        s.cyl = layout({0, 270}, {0, 1}, {0.55, 0.72});
        s.litres = 0.904; s.boreStroke = 1.353; s.compression = 9.2; s.idle = 1200; s.redline = 9000; s.inertia = 0.055;
        s.breath = 1.8; s.friction = 0.6; s.evo = 122; s.evc = 380; s.ivo = 340; s.ivc = 592; s.burnVar = 0.07; s.topVar = 0.5; s.burnDur = 60;
        s.headerDia = 0.0375;
        s.exhaust = {{0.55, 0.0375, 11000, 0.98}, {0.42, 0.095, 6500, 0.95}, {0.08, 0.042, 12000, 0.99}};
        s.crossAfter = 0; s.crossMix = 0.40; s.steep = 1.25; s.exNoise = 1.2; s.crackle = 0.40;
        s.runnerLen = 0.18; s.plenum = 0.8; s.ductLen = 0.18;
        s.inLevel = 0.45; s.mechLevel = 0.28;      // air-cooled fins and desmo rockers: a busy top end
        s.dryClutch = 0.4;
        s.mass = 280; s.vmax = 208; s.gears = 6; s.spread = 2.9; s.shiftTime = 0.14;    // with rider; tops out near 200 km/h
        s.block = {{950, 2100, 4100}};
        s.grip = 0.95; s.squeal = 0.7; s.pedalTime = 0.14;
    });

    add("KTM 790 Duke", "799 cc parallel twin, 75 degree offset crank, 285/435 firing", [](EngineSpec& s) {
        s.reductionStart = true; s.caseLevel = 0.04; s.starterDecay = 20; s.startOpen = 1;
        s.spragStart = true; s.startLoud = 1.1; s.startHiss = 0.25; s.fadeCrank = true;
        // LC8c: crankpins offset 75 degrees give firing gaps of 285 and 435, a V-twin beat on an inline twin.
        s.cyl = layout({0, 285}, {0, 0}, {0.42, 0.50});
        s.litres = 0.799; s.boreStroke = 1.34; s.compression = 12.7; s.rodRatio = 1.9;
        s.idle = 1400; s.redline = 10000; s.inertia = 0.045;
        s.breath = 1.2; s.evo = 118; s.evc = 386; s.ivo = 334; s.ivc = 606; s.friction = 1.3; s.burnVar = 0.035; s.topVar = 0.5;
        s.headerDia = 0.041;
        s.exhaust = {{0.48, 0.046, 11500, 0.985}, {0.36, 0.088, 5000, 0.93}, {0.14, 0.050, 10500, 0.97}};
        s.steep = 1.18; s.exNoise = 0.92; s.crackle = 0.22; s.catalyst = 0.25;
        s.runnerLen = 0.17; s.plenum = 1.8; s.ductLen = 0.32;
        s.inLevel = 0.43; s.mechLevel = 0.17; s.gearWhine = 0.08;
        s.mass = 189; s.vmax = 230; s.gears = 6; s.spread = 2.7; s.shiftTime = 0.07;
        s.block = {{950, 2100, 4100}};
        s.grip = 0.95; s.squeal = 0.7; s.pedalTime = 0.13;
    });

    add("Cruiser V-twin", "1.8 L, 45 degree, uneven potato-potato beat", [](EngineSpec& s) {
        s.reductionStart = true; s.startClatter = 1; s.startLoud = 2; s.coldTurns = 2.3;
        s.caseLevel = 0.04; s.startOpen = 1; s.starterDecay = 20; s.starterGear = 0.06;
        // A shared crankpin gives firing gaps of 315 and 405 degrees.
        s.cyl = layout({0, 315}, {0, 0}, {0.37, 0.51});
        s.litres = 1.8; s.boreStroke = 0.9; s.compression = 9.6; s.idle = 780; s.redline = 5600; s.inertia = 0.18;
        s.evo = 116; s.evc = 388; s.ivo = 332; s.ivc = 604; s.burnVar = 0.09;
        s.headerDia = 0.046;
        s.exhaust = {{0.30, 0.060, 12000, 0.98}, {0.26, 0.070, 8300, 0.98}, {0.065, 0.0545, 12000, 0.99}};
        s.steep = 1.4; s.exNoise = 0.9; s.airHz = 8900; s.puffs = 0.6; s.crackle = 0.25; s.inLevel = 0.35; s.mechLevel = 0.08; s.chatter = 0.015;
        s.runnerLen = 0.16; s.plenum = 0.7; s.mass = 400; s.vmax = 185; s.gears = 6; s.spread = 3.3;
        s.block = {{700, 1500, 3100}};
        s.grip = 0.85; s.squeal = 0.7;
    });

    add("Two-stroke Dirt Bike", "200 cc single with an expansion chamber", [](EngineSpec& s) {
        s.reductionStart = true; s.startOpen = 1;
        s.kind = Kind::TwoStroke;
        s.cyl = layout({0}, {0}, {0.34});
        s.litres = 0.20; s.friction = 1.2; s.walls = 0.45; s.boreStroke = 0.92; s.compression = 13; s.idle = 1700; s.redline = 9200; s.inertia = 0.011;
        s.breath = 1.9; s.evo = 86; s.ivo = 116; s.burnVar = 0.10; s.burnDur = 46;
        s.headerDia = 0.040;
        // header, diffuser, belly, baffle cone, stinger, silencer
        s.exhaust = {{0.43, 0.051, 12000, 0.99}, {0.19, 0.069, 12000, 0.99}, {0.08, 0.095, 12000, 0.99},
                     {0.04, 0.052, 12000, 0.99}, {0.135, 0.018, 12000, 0.98}, {0.45, 0.032, 1150, 0.88}};
        s.steep = 1.05; s.exNoise = 0.8; s.puffs = 0.35; s.crackle = 0.08; s.runnerLen = 0.12; s.plenum = 0.6; s.ductLen = 0.25;
        s.inLevel = 0.40; s.mechLevel = 0.05; s.chatter = 0.02; s.mass = 180; s.vmax = 125; s.gears = 5; s.spread = 2.7; s.shiftTime = 0.09;
        s.block = {{1300, 2800, 5000}};
        s.grip = 0.60; s.squeal = 0; s.pedalTime = 0.12;
    });

    add("Semi-truck Diesel", "13 L turbo six, clatter and whistle", [](EngineSpec& s) {
        s.diesel = true;
        s.cyl = layout(even(6), {0}, {0.40, 0.45, 0.50, 0.42, 0.48, 0.52});
        s.litres = 13; s.boreStroke = 0.81; s.compression = 16.5; s.idle = 600; s.redline = 2150; s.inertia = 3.4;
        s.evo = 126; s.evc = 372; s.ivo = 348; s.ivc = 580; s.burnVar = 0.05; s.friction = 1.3;
        s.headerDia = 0.055;
        s.exhaust = {{0.25, 0.080, 2600, 0.85}, {2.2, 0.127, 5000, 0.97}, {0.9, 0.260, 2200, 0.93}, {1.6, 0.127, 5000, 0.97}};
        s.steep = 0.8; s.blown = Blown::Turbo; s.boostBar = 1.9; s.spool = 1.9; s.whistle = 1.8; s.plenum = 12;
        s.inLevel = 0.30; s.mechLevel = 0.62; s.mass = 17000; s.vmax = 105; s.gears = 9; s.spread = 7.5; s.shiftTime = 0.45;
        s.block = {{620, 1450, 2700}};
        s.grip = 0.35; s.pedalTime = 0.30;
    });

    add("Radial Aircraft", "30 L nine-cylinder and a big propeller", [](EngineSpec& s) {
        // Fires every second cylinder around the circle: 1-3-5-7-9-2-4-6-8.
        s.cyl = layout(even(9), {0}, {0.35, 0.48, 0.62, 0.75, 0.90, 0.42, 0.55, 0.70, 0.82});
        s.litres = 30; s.boreStroke = 0.89; s.compression = 6.7; s.idle = 520; s.redline = 2400; s.inertia = 11;
        s.evo = 112; s.evc = 390; s.ivo = 338; s.ivc = 600; s.burnVar = 0.13;
        s.headerDia = 0.072;
        s.exhaust = {{0.60, 0.120, 9000, 0.98}, {0.40, 0.120, 9000, 0.98}};
        s.steep = 1.1; s.crackle = 0.3; s.exNoise = 0.7; s.airHz = 3200; s.plenum = 14; s.runnerLen = 0.6;
        s.inLevel = 0.2; s.mechLevel = 0.22; s.propeller = true; s.propGear = 0.5625; s.propBlades = 3; s.propLevel = 0.75;
        s.block = {{520, 1200, 2400}};
        s.pedalTime = 0.9;                            // a big lever, moved with care
    });

    return list;
}

// =============================================================================
//  6. MICROPHONES, SPACE AND MASTERING
// =============================================================================

enum class Mic { Outside = 0, EngineBay = 1, Cabin = 2 };
[[maybe_unused]] static const char* micName(int m) { return m == 0 ? "Outside" : (m == 1 ? "Engine bay" : "Cabin"); }

class Studio {
    struct Space {
        Delay fdn[4], ground[2];
        double fl[4]{};
        OnePole fdLp[4], dcOut[2];
        Biquad boom[2];
        Space() {
            const double len[4] = {0.0297, 0.0371, 0.0411, 0.0437};
            for (int i = 0; i < 4; ++i) { fdn[i].init(len[i] * RATE); fl[i] = len[i] * RATE; fdLp[i].set(2600, RATE); }
            ground[0].init(400); ground[1].init(400);
            for (int c = 0; c < 2; ++c) {
                dcOut[c].set(30, RATE); boom[c].bandpass(95, 0.9, RATE);
            }
        }
        void run(double& L, double& R, int m, double wet) {
            if (m == 2) { L += 0.9 * boom[0].run(L); R += 0.9 * boom[1].run(R); }
            // reflection off the ground, then a small diffuse space
            ground[0].write(L); ground[1].write(R);
            if (m == 0) { L += 0.30 * ground[0].read(173); R += 0.30 * ground[1].read(191); }
            double f[4], sum = 0;
            for (int i = 0; i < 4; ++i) { f[i] = fdLp[i].lp(fdn[i].read(fl[i])) * 0.80; sum += f[i]; }
            for (int i = 0; i < 4; ++i) fdn[i].write((i & 1 ? R : L) * 0.5 + f[i] - 0.5 * sum);
            L += wet * (f[0] + f[2] - f[3]) * 1.4; R += wet * (f[1] + f[3] - f[2]) * 1.4;
            L = dcOut[0].hp(L); R = dcOut[1].hp(R);
        }
    } scene, airPath, hissPath;

public:
    std::atomic<int> mic{0};
    std::atomic<double> volume{0.8};
    std::atomic<double> levelControl{1.0};       // 0 = off: idle is as quiet next to full throttle as it really is

    Studio() {
        for (int c = 0; c < 2; ++c) {
            wall[c].lowpass(620, 0.6, RATE); exLp[c].lowpass(1500, 0.6, RATE);
            hissWall[c] = wall[c]; hissEx[c] = exLp[c];
        }
        inLp.lowpass(1500, 0.6, RATE); meLp.lowpass(1400, 0.6, RATE);
        hissIn = inLp;
        // half-band low-pass that takes the 96 kHz simulation down to 48 kHz
        double sum = 0;
        for (int i = 0; i < TAPS; ++i) {
            double x = i - (TAPS - 1) / 2.0;
            double h = x == 0 ? 0.46 : std::sin(PI * 0.46 * x) / (PI * x);
            h *= 0.42 - 0.5 * std::cos(2 * PI * i / (TAPS - 1)) + 0.08 * std::cos(4 * PI * i / (TAPS - 1));
            fir[i] = h; sum += h;
        }
        for (double& h : fir) h /= sum;
    }

    void forget() { env = 0; gain = 0.3; lift = 1; }

    void render(Engine& e, float* out, int frames, double fade0 = 1, double fade1 = 1) {
        const int m = mic.load();
        const double vol = volume.load(), power = -0.55 * levelControl.load();
        const double roadLevel = m == 0 ? 0.6 : m == 1 ? 0.3 : 0.8;
        const bool stereoWind = !e.spec.plain && !e.spec.propeller && !e.spec.flap;
        e.inCabin = m == static_cast<int>(Mic::Cabin);
        for (int n = 0; n < frames; ++n) {
            for (int k = 0; k < 2; ++k) {
                double a, b, c, d; e.step(a, b, c, d);
                hist[0][pos] = a; hist[1][pos] = b; hist[2][pos] = c; hist[3][pos] = d; hist[4][pos] = e.road; hist[5][pos] = e.wind;
                for (int i = 0; i < 3; ++i) hist[6 + i][pos] = e.hissDelta[i];
                pos = (pos + 1) % TAPS;
            }
            double s[9]{};
            for (int i = 0; i < TAPS; ++i) {
                int j = pos + i; if (j >= TAPS) j -= TAPS;
                for (int q = 0; q < 9; ++q) s[q] += fir[i] * hist[q][j];
            }
            double L, R, wet;
            if (m == 0)      { L = s[0] + 0.55 * s[2] + 0.8 * s[3]; R = s[1] + 0.55 * s[2] + 0.8 * s[3]; L += roadLevel * s[4]; R += roadLevel * s[4]; wet = 0.16; }
            else if (m == 1) { double x = 1.5 * s[2] + 2.6 * s[3] + roadLevel * s[4]; L = 0.45 * exLp[0].run(s[0]) + x; R = 0.45 * exLp[1].run(s[1]) + x; wet = 0.10; }
            else {
                double x = 1.2 * inLp.run(s[2]) + 1.2 * meLp.run(s[3]) + 0.10 * s[2] + roadLevel * s[4];
                L = wall[0].run(s[0]) * 0.85 + 0.05 * s[0] + x; R = wall[1].run(s[1]) * 0.85 + 0.05 * s[1] + x;
                wet = 0.05;
            }
            scene.run(L, R, m, wet);
            double wl = roadLevel * s[5], wr = wl;
            airPath.run(wl, wr, m, wet);

            // A recorder's level control: idle stays audible, full throttle does not clip.
            const double pk = 0.5 * (L * L + R * R);
            env += (pk > env ? 0.0009 : 0.00010) * (pk - env);
            const double lvl = std::sqrt(env) + 1e-4;
            const double g = std::pow(lvl / 0.9, power) * 0.24;
            gain += 0.002 * (std::min(g, 1.6) - gain);
            const bool start = e.startSounds();                              // 3 dB louder until the engine has settled
            lift += ((start ? 1.41 : 1) - lift) * (start ? 0.004 : 0.00003);
            const double fade = (fade0 + (fade1 - fade0) * n / frames) * lift;
            L *= gain * vol * fade * 1.15; R *= gain * vol * fade * 1.15;
            // Replace only the wind after level control, including its reflections.
            if (stereoWind) {
                double l, r; e.airflow(m, l, r);
                L += (l - gain * wl) * vol * fade * 1.15;
                R += (r - gain * wr) * vol * fade * 1.15;
            }
            // Match the microphone and room without changing the recorder gain.
            for (int i = 6; i < 8; ++i) {
                if (m == 1) s[i] = 0.45 * hissEx[i - 6].run(s[i]);
                if (m == 2) s[i] = 0.85 * hissWall[i - 6].run(s[i]) + 0.05 * s[i];
            }
            const double inlet = m == 0 ? 0.55 * s[8] : m == 1 ? 1.5 * s[8] : 1.2 * hissIn.run(s[8]) + 0.1 * s[8];
            double dl = s[6] + inlet, dr = s[7] + inlet;
            hissPath.run(dl, dr, m, wet);
            const double amount = gain * vol * fade * 1.15 * smooth01(e.hissBlend);
            L += dl * amount; R += dr * amount;
            out[2 * n]     = static_cast<float>(limit(L));
            out[2 * n + 1] = static_cast<float>(limit(R));
        }
    }

private:
    static constexpr int TAPS = 47;
    double fir[TAPS]{}, hist[9][TAPS]{};
    int pos = 0;
    Biquad wall[2], exLp[2], inLp, meLp;
    Biquad hissWall[2], hissEx[2], hissIn;
    double env = 0.0, gain = 0.3;
    double lift = 1;                             // louder while starting
    static double limit(double x) {                                           // clean to 0.6, then rounds off
        const double a = std::fabs(x);
        if (a <= 0.6) return x;
        const double y = 0.6 + 0.38 * std::tanh((a - 0.6) / 0.38);
        return x < 0 ? -y : y;
    }
};

// =============================================================================
//  7. AUTO-DRIVER: works the pedals for the demo mode and for WAV rendering
// =============================================================================

class AutoDriver {
public:
    void reset() { tp = 0; phase = 0; top = 0; }
    void drive(Engine& e, double dt) {
        const Telemetry tm = e.telemetry();
        const EngineSpec& s = e.spec;
        tp += dt;
        double gas = 0, brk = 0;
        auto next = [&] { ++phase; tp = 0; };
        e.setClutch(0); e.setAutomatic(false); e.setStall(false);
        if (s.propeller) {                                                       // aircraft run-up
            switch (phase) {
                case 0: gas = 0;                              if (tp > 5)  next(); break;
                case 1: gas = 0.40 * smooth01(tp / 3);        if (tp > 5)  next(); break;
                case 2: gas = 0.40 * (1 - tp);                if (tp > 3)  next(); break;
                case 3: gas = smooth01(tp / 4);               if (tp > 10) next(); break;
                case 4: gas = 0.55;                           if (tp > 4)  next(); break;
                default: gas = 0;                             if (tp > 5) { phase = 0; tp = 0; } break;
            }
            e.setThrottle(gas); e.setBrake(0);
            return;
        }
        if (s.flap) {                                                            // gas, seconds
            static const double act[][2] = {{0, 1.6}, {0.7, 0.25}, {0, 1.1}, {1, 1.3}, {0, 1.4}, {0.45, 0.6}, {0, 0.35}, {0.5, 0.12}, {0, 0.16},
                                            {0.5, 0.12}, {0, 0.16}, {0.6, 0.2}, {0, 1.6}, {1, 3.6}, {0, 1.0}, {0.4, 0.9}, {0, 1.5}};
            const int steps = static_cast<int>(sizeof act / sizeof act[0]);
            if (tp > act[phase % steps][1]) next();
            e.setThrottle(act[phase % steps][0]); e.setBrake(0);
            return;
        }
        const bool canShift = !tm.shifting && tp > 0.35;
        const int  last = std::min(s.diesel ? 6 : 4, s.gears);
        switch (phase) {
            case 0: if (tp > 3.2) next(); break;                                 // start and settle
            case 1: gas = tp < 0.22 ? 0.40 : 0; if (tp > 1.3) next(); break;     // a small blip, then a bigger one
            case 2: gas = tp < 0.34 ? 0.80 : 0; if (tp > 1.6) next(); break;
            case 3:                                                              // up to the limiter and hold it there
                if (top == 0 && (tm.limiter || tp > 3)) top = tp;
                gas = top == 0 || tp < top + 0.65 ? 1.0 : 0;
                if (top > 0 && tp > top + 2.3) { top = 0; next(); e.shift(+1); }
                break;
            case 4:                                                              // brake and gas together: launch control
                gas = tp > 0.35 ? 1.0 : 0; brk = 1.0;
                if (tp > (tm.launch ? 1.5 : 0.55)) next();
                break;
            case 5:                                                              // flat out through the gears
                gas = 1.0;
                if (canShift && tm.gear > 0 && tm.rpm > s.redline * 0.975 && std::fabs(tm.slip) < 0.3) {
                    if (tm.gear < last) { e.shift(+1); tp = 0.36 + 0.001 * tm.gear; } else next();
                }
                if (tp > 9) next();
                break;
            case 6: gas = 0; if (tp > 1.0) { next(); if (tm.gear < s.gears) e.shift(+1); } break;     // lift
            case 7: gas = 0.25; if (tp > 1.8) { next(); e.shift(-1); } break;    // cruise
            case 8:                                                              // drop a gear and go again
                gas = 1.0;
                if (tp > 1.9 || (tp > 0.5 && tm.rpm > s.redline * 0.985)) next();
                break;
            case 9:                                                              // brake hard, down through the gears
                brk = 0.75;
                if (canShift && tm.gear > 1 && e.gearRpm(tm.gear - 1) < s.redline * 0.80) { e.shift(-1); tp = 0.01; }
                if (tm.kmh < 2) { e.neutral(); next(); }
                if (tp > 10) { e.neutral(); next(); }
                break;
            default: brk = 0.5; if (tp > 2.2) { phase = 1; tp = 0; } break;
        }
        e.setThrottle(gas); e.setBrake(brk);
    }
private:
    double tp = 0, top = 0; int phase = 0;
};

// =============================================================================
//  8. WAV FILES
// =============================================================================

class WavWriter {
public:
    bool open(const std::string& path) {
        f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        n = 0; header(); return true;
    }
    void write(const float* x, size_t samples) {
        if (!f) return;
        std::vector<unsigned char> b(samples * 2);
        for (size_t i = 0; i < samples; ++i) {
            int v = static_cast<int>(std::lround(clampd(x[i], -1, 1) * 32767));
            b[2 * i] = static_cast<unsigned char>(v & 255); b[2 * i + 1] = static_cast<unsigned char>((v >> 8) & 255);
        }
        std::fwrite(b.data(), 1, b.size(), f); n += static_cast<uint32_t>(b.size());
        std::fseek(f, 0, SEEK_SET); header(); std::fseek(f, 0, SEEK_END);   // stays valid if the window is closed
    }
    void close() { if (f) { std::fseek(f, 0, SEEK_SET); header(); std::fclose(f); f = nullptr; } }
    bool active() const { return f != nullptr; }
    ~WavWriter() { close(); }
private:
    FILE* f = nullptr; uint32_t n = 0;
    void u32(uint32_t v) { unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)}; std::fwrite(b, 1, 4, f); }
    void u16(uint16_t v) { unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)}; std::fwrite(b, 1, 2, f); }
    void header() {
        std::fwrite("RIFF", 1, 4, f); u32(36 + n); std::fwrite("WAVEfmt ", 1, 8, f);
        u32(16); u16(1); u16(2); u32(RATE); u32(RATE * 4); u16(4); u16(16);
        std::fwrite("data", 1, 4, f); u32(n);
    }
};

// An engine's name as a file name: only letters, digits, dots and dashes.
[[maybe_unused]] static std::string fileName(std::string name) {
    for (char& c : name) if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') c = '_';
    return name;
}

[[maybe_unused]] static bool renderFile(const EngineSpec& spec, const std::string& path, double seconds, int mic = 0, bool log = false) {
    Engine e(spec); Studio st; AutoDriver d; WavWriter w;
    st.mic = mic; st.volume = 0.9;
    if (!w.open(path)) { std::fprintf(stderr, "Cannot write %s\n", path.c_str()); return false; }
    e.start();
    const int block = 256; std::vector<float> buf(block * 2);
    const long total = static_cast<long>(seconds * RATE); double peakRpm = 0, peakKw = 0;
    for (long i = 0, k = 0; i < total; i += block, ++k) {
        d.drive(e, block / static_cast<double>(RATE));
        const double left = static_cast<double>(total - i) / RATE;
        st.render(e, buf.data(), block, clampd(left / 0.6, 0, 1), clampd((left - block / (double)RATE) / 0.6, 0, 1));
        w.write(buf.data(), buf.size());
        const Telemetry t = e.telemetry();
        peakRpm = std::max(peakRpm, t.rpm); peakKw = std::max(peakKw, t.kw);
        if (log && k % 19 == 0)
            std::printf("%6.2f rpm %6.0f gear %d v %5.1f thr %.2f map %.2f boost %.2f kW %5.0f\n",
                        static_cast<double>(i) / RATE, t.rpm, t.gear, t.kmh, t.throttle, t.map, t.boost, t.kw);
    }
    w.close();
    std::printf("%-22s -> %s   (peak %.0f rpm, %.0f kW)\n", spec.name.c_str(), path.c_str(), peakRpm, peakKw);
    return true;
}

#ifndef FIRING_ORDER_NO_APP
// =============================================================================
//  9. LIVE AUDIO OUTPUT: talks straight to the operating system
// =============================================================================

using FillFn = std::function<void(float* stereo, int frames)>;
constexpr int BLOCK = 512;

static void toPcm(const float* in, int16_t* out, int n) {
    for (int i = 0; i < n; ++i) out[i] = static_cast<int16_t>(std::lround(clampd(in[i], -1, 1) * 32767));
}

#if defined(_WIN32)
class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        WAVEFORMATEX wf{}; wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = RATE;
        wf.wBitsPerSample = 16; wf.nBlockAlign = 4; wf.nAvgBytesPerSec = RATE * 4;
        ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (waveOutOpen(&dev, WAVE_MAPPER, &wf, reinterpret_cast<DWORD_PTR>(ev), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            err = "no Windows audio output device could be opened"; return false;
        }
        run = true;
        th = std::thread([this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); flushDenormals();
            std::vector<float> f(BLOCK * 2);
            for (int i = 0; i < NB; ++i) {
                hdr[i] = WAVEHDR{}; hdr[i].lpData = reinterpret_cast<LPSTR>(pcm[i]); hdr[i].dwBufferLength = BLOCK * 4;
                waveOutPrepareHeader(dev, &hdr[i], sizeof(WAVEHDR)); hdr[i].dwFlags |= WHDR_DONE;
            }
            while (run) {
                bool any = false;
                for (auto& h : hdr) if (h.dwFlags & WHDR_DONE) {
                    fill(f.data(), BLOCK); toPcm(f.data(), reinterpret_cast<int16_t*>(h.lpData), BLOCK * 2);
                    h.dwFlags &= ~static_cast<DWORD>(WHDR_DONE); waveOutWrite(dev, &h, sizeof(WAVEHDR)); any = true;
                }
                if (!any) WaitForSingleObject(ev, 50);
            }
        });
        return true;
    }
    void stop() {
        if (!run) return;
        run = false; SetEvent(ev); th.join();
        waveOutReset(dev); for (auto& h : hdr) waveOutUnprepareHeader(dev, &h, sizeof(WAVEHDR));
        waveOutClose(dev); CloseHandle(ev);
    }
    ~AudioOut() { stop(); }
private:
    static constexpr int NB = 5;
    HWAVEOUT dev = nullptr; HANDLE ev = nullptr; WAVEHDR hdr[NB]{}; int16_t pcm[NB][BLOCK * 2]{};
    std::thread th; std::atomic<bool> run{false}; FillFn fill;
};

#elif defined(__APPLE__)
class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        AudioStreamBasicDescription d{}; d.mSampleRate = RATE; d.mFormatID = kAudioFormatLinearPCM;
        d.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        d.mBytesPerPacket = d.mBytesPerFrame = 4; d.mFramesPerPacket = 1; d.mChannelsPerFrame = 2; d.mBitsPerChannel = 16;
        if (AudioQueueNewOutput(&d, cb, this, nullptr, nullptr, 0, &q) != noErr) { err = "no macOS audio output could be opened"; return false; }
        run = true;
        for (int i = 0; i < 4; ++i) { AudioQueueBufferRef b; AudioQueueAllocateBuffer(q, BLOCK * 4, &b); cb(this, q, b); }
        AudioQueueStart(q, nullptr); return true;
    }
    void stop() { if (run) { run = false; AudioQueueStop(q, true); AudioQueueDispose(q, true); } }
    ~AudioOut() { stop(); }
private:
    static void cb(void* u, AudioQueueRef q, AudioQueueBufferRef b) {
        auto* self = static_cast<AudioOut*>(u); if (!self->run) return;
        flushDenormals(); float f[BLOCK * 2]; self->fill(f, BLOCK);
        toPcm(f, static_cast<int16_t*>(b->mAudioData), BLOCK * 2);
        b->mAudioDataByteSize = BLOCK * 4; AudioQueueEnqueueBuffer(q, b, 0, nullptr);
    }
    AudioQueueRef q = nullptr; std::atomic<bool> run{false}; FillFn fill;
};

#else   // Linux: ALSA, loaded at run time so no -dev package is needed (works with PipeWire / PulseAudio too)
static void alsaSilent(const char*, int, const char*, int, const char*, ...) {}

class AudioOut {
public:
    bool start(FillFn fn, std::string& err) {
        fill = std::move(fn);
        lib = dlopen("libasound.so.2", RTLD_NOW);
        if (!lib) { err = "libasound.so.2 (ALSA) is not installed"; return false; }
        auto open = reinterpret_cast<int (*)(void**, const char*, int, int)>(dlsym(lib, "snd_pcm_open"));
        auto params = reinterpret_cast<int (*)(void*, int, int, unsigned, unsigned, int, unsigned)>(dlsym(lib, "snd_pcm_set_params"));
        writei = reinterpret_cast<long (*)(void*, const void*, unsigned long)>(dlsym(lib, "snd_pcm_writei"));
        recover = reinterpret_cast<int (*)(void*, int, int)>(dlsym(lib, "snd_pcm_recover"));
        closeFn = reinterpret_cast<int (*)(void*)>(dlsym(lib, "snd_pcm_close"));
        // ALSA prints its own complaints to stderr; keep them off the dashboard.
        auto quiet = reinterpret_cast<int (*)(void*)>(dlsym(lib, "snd_lib_error_set_handler"));
        if (quiet) quiet(reinterpret_cast<void*>(&alsaSilent));
        if (!open || !params || !writei || !recover || !closeFn || open(&pcm, "default", 0, 0) < 0) { err = "no ALSA output device could be opened"; return false; }
        if (params(pcm, 2 /*S16_LE*/, 3 /*interleaved*/, 2, RATE, 1, 45000) < 0) { closeFn(pcm); err = "the audio device refused 48 kHz stereo"; return false; }
        run = true;
        th = std::thread([this] {
            flushDenormals();
            std::vector<float> f(BLOCK * 2); std::vector<int16_t> s(BLOCK * 2);
            while (run) {
                fill(f.data(), BLOCK); toPcm(f.data(), s.data(), BLOCK * 2);
                int done = 0;
                while (done < BLOCK && run) {
                    long r = writei(pcm, s.data() + done * 2, static_cast<unsigned long>(BLOCK - done));
                    if (r < 0) { if (recover(pcm, static_cast<int>(r), 1) < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); break; } }
                    else done += static_cast<int>(r);
                }
            }
        });
        return true;
    }
    void stop() { if (run) { run = false; th.join(); closeFn(pcm); } }
    ~AudioOut() { stop(); }
private:
    void *lib = nullptr, *pcm = nullptr;
    long (*writei)(void*, const void*, unsigned long) = nullptr;
    int (*recover)(void*, int, int) = nullptr; int (*closeFn)(void*) = nullptr;
    std::thread th; std::atomic<bool> run{false}; FillFn fill;
};
#endif

// =============================================================================
//  10. KEYBOARD, CONTROLLER AND SCREEN
// =============================================================================

// Send a UTF-8 string to the terminal in one go.
static void screenWrite(const std::string& s) {
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    DWORD done = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), w.data(), static_cast<DWORD>(n), &done, nullptr);
#else
    std::fwrite(s.data(), 1, s.size(), stdout); std::fflush(stdout);
#endif
}

enum Key { KNone = 0, KUp = 1000, KDown, KLeft, KRight };

#if defined(_WIN32)
  #define KEYS_ON  ""
  #define KEYS_OFF ""
#else
  #define KEYS_ON  "\x1b[>11u\x1b[?1004h"        // ask for key-up and focus reports; others ignore this
  #define KEYS_OFF "\x1b[?1004l\x1b[<u"
#endif

class Console {
public:
    bool gas = false, braking = false, clutch = false;
    bool realKeys = false;                                           // true once we know the terminal reports key-up
    double gasLevel() const { return gas ? (realKeys || repeating ? 1.0 : 0.35) : 0.0; }
    static bool tooSmall() {                                         // under 80 x 24; false if unknown
#if defined(_WIN32)
        CONSOLE_SCREEN_BUFFER_INFO i;
        if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &i)) return false;
        return i.srWindow.Right - i.srWindow.Left + 1 < 80 || i.srWindow.Bottom - i.srWindow.Top + 1 < 24;
#else
        winsize w{};
        if (ioctl(1, TIOCGWINSZ, &w) != 0 || !w.ws_col || !w.ws_row) return false;
        return w.ws_col < 80 || w.ws_row < 24;
#endif
    }

#if defined(_WIN32)
    Console() {
        hin = GetStdHandle(STD_INPUT_HANDLE); hout = GetStdHandle(STD_OUTPUT_HANDLE);
        GetConsoleMode(hin, &oldIn); GetConsoleMode(hout, &oldOut); oldCp = GetConsoleOutputCP();
        SetConsoleMode(hin, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT);
        SetConsoleMode(hout, oldOut | 0x0001 | 0x0004 /*ANSI colours*/); SetConsoleOutputCP(65001);
        enter(); realKeys = true;
    }
    ~Console() { leave(); SetConsoleMode(hin, oldIn); SetConsoleMode(hout, oldOut); SetConsoleOutputCP(oldCp); }
    std::vector<int> poll() {                                        // Windows reports real key-up events
        std::vector<int> keys; DWORD n = 0;
        while (GetNumberOfConsoleInputEvents(hin, &n) && n > 0) {
            INPUT_RECORD r; DWORD got = 0; if (!ReadConsoleInputW(hin, &r, 1, &got) || !got) break;
            if (r.EventType == FOCUS_EVENT && !r.Event.FocusEvent.bSetFocus) gas = braking = clutch = false;
            if (r.EventType != KEY_EVENT) continue;
            const auto& k = r.Event.KeyEvent; const bool down = k.bKeyDown != 0; const WORD vk = k.wVirtualKeyCode;
            int code = 0;
            if (vk == VK_UP) code = KUp; else if (vk == VK_DOWN) code = KDown; else if (vk == VK_LEFT) code = KLeft; else if (vk == VK_RIGHT) code = KRight;
            else if (k.uChar.UnicodeChar) code = k.uChar.UnicodeChar;
            if (vk == 'W' || vk == VK_UP) { gas = down; if (down) keys.push_back('w'); continue; }
            if (vk == 'S' || vk == VK_DOWN) { braking = down; if (down) keys.push_back('s'); continue; }
            if (vk == 'V') { clutch = down; continue; }
            if (down && held(vk)) continue;                          // ignore auto-repeat, one press is one action
            if (vk < 256) isDown[vk] = down;
            if (down && code) keys.push_back(code);
        }
        return keys;
    }
private:
    bool repeating = false, isDown[256]{};
    bool held(WORD vk) const { return vk < 256 && isDown[vk] && vk != VK_OEM_PLUS && vk != VK_OEM_MINUS && vk != VK_ADD && vk != VK_SUBTRACT; }
    HANDLE hin, hout; DWORD oldIn = 0, oldOut = 0; UINT oldCp = 0;
#else
    Console() {
        tcgetattr(0, &old); termios t = old; t.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO); t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &t); enter();
    }
    ~Console() { leave(); tcsetattr(0, TCSANOW, &old); }
    // Modern terminals (kitty, Ghostty, WezTerm, foot, iTerm2, recent others) can report when
    // a key is let go; we ask for that. Older ones only repeat a held key, so there the first
    // press is held until repeat begins, and the pedal lifts soon after the repeats stop.
    std::vector<int> poll() {
        std::vector<int> keys; char b[256]; ssize_t n;
        while ((n = read(0, b, sizeof b)) > 0) in.append(b, static_cast<size_t>(n));
        const auto now = Clock::now();
        size_t i = 0;
        while (i < in.size()) {
            const unsigned char c = static_cast<unsigned char>(in[i]);
            if (c != 27) { press(c, 1, now, keys); ++i; continue; }
            if (i + 1 >= in.size()) { ++i; continue; }                           // a lone Escape key
            if (in[i + 1] != '[' && in[i + 1] != 'O') { i += 2; continue; }
            size_t e = i + 2;
            while (e < in.size() && !(in[e] >= '@' && in[e] <= '~')) ++e;
            if (e >= in.size()) break;                                           // sequence not complete yet
            sequence(in.substr(i + 2, e - i - 2), in[e], now, keys);
            i = e + 1;
        }
        in.erase(0, i);
        if (!realKeys) {
            if (now > gasUntil) gas = repeating = false;
            if (now > brakeUntil) braking = false;
            if (now > clutchUntil) clutch = false;
        }
        return keys;
    }
private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point gasUntil{}, brakeUntil{}, clutchUntil{}, launchUntil{};
    std::string in; bool repeating = false;

    void sequence(const std::string& p, char end, Clock::time_point now, std::vector<int>& keys) {
        if (end == 'O' && p.empty()) { gas = braking = clutch = false; return; }   // window lost focus
        int code = 0, mods = 1, event = 1;
        std::sscanf(p.c_str(), "%d", &code);
        const size_t semi = p.find(';');
        if (semi != std::string::npos) std::sscanf(p.c_str() + semi + 1, "%d:%d", &mods, &event);
        if (end == 'u') { realKeys = true; if (((mods - 1) & 4) && code == 'c') code = 3; }
        else if (end >= 'A' && end <= 'D') { const int k[4] = {KUp, KDown, KRight, KLeft}; code = k[end - 'A']; }
        else return;
        press(code, event, now, keys);
    }
    void press(int k, int event, Clock::time_point now, std::vector<int>& keys) {   // event: 1 down, 2 repeat, 3 up
        if (k >= 'A' && k <= 'Z') k += 32;
        if (k == KUp) k = 'w';
        if (k == KDown) k = 's';
        auto pedalKey = [&](bool& on, Clock::time_point& until) {
            if (realKeys) { on = event != 3; return; }
            if (on && k == 'w') repeating = true;
            until = now + std::chrono::milliseconds(on ? 140 : 560); on = true;
        };
        if (k == 'w') pedalKey(gas, gasUntil);
        else if (k == 's') pedalKey(braking, brakeUntil);
        else if (k == 'v') { pedalKey(clutch, clutchUntil); return; }
        else if (event == 2 && k != '+' && k != '=' && k != '-') return;             // one press is one action
        else if (k == 'b' && !realKeys) {                                            // a held key looks like many presses here
            const bool repeat = now < launchUntil;
            launchUntil = now + std::chrono::milliseconds(repeat ? 200 : 700);
            if (repeat) return;
        }
        if (event != 3) keys.push_back(k);
    }
    termios old{};
#endif
    static void enter() { screenWrite("\x1b[?1049h\x1b[?25l\x1b[2J" KEYS_ON); }
    static void leave() { screenWrite(KEYS_OFF "\x1b[0m\x1b[?25h\x1b[?1049l"); }
};

#if defined(_WIN32)
// XInput is loaded at run time: nothing to link, and the program still runs without it.
// The layout is standard XInput. DualShock pads in XInput mode (DS4Windows, Steam) map
// Cross=A, Circle=B, Square=X, Triangle=Y, L1/R1=LB/RB, L2/R2=LT/RT.
class Gamepad {
public:
    Gamepad() {
        const wchar_t* libs[] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
        for (const wchar_t* name : libs) {
            HMODULE h = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!h) continue;
            getState = reinterpret_cast<GetStateFn>(reinterpret_cast<void*>(GetProcAddress(h, "XInputGetState")));
            if (getState) { lib = h; break; }
            FreeLibrary(h);
        }
    }
    ~Gamepad() { if (lib) FreeLibrary(lib); }
    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;

    bool connected() const { return slot >= 0; }
    bool used() const { return activity; }
    double gas() const { return gasLevel; }
    double brake() const { return brakeLevel; }
    double clutch() const { return clutchLevel; }

    std::vector<int> poll() {
        std::vector<int> keys;
        activity = false;
        if (!getState) return keys;
        XINPUT_STATE st{};
        if (slot >= 0 && getState(slot, &st) != ERROR_SUCCESS) {
            slot = -1; havePrev = false; activity = false;
            nextScan = Clock::time_point{};                     // one scan now for another pad, then throttle
        }
        if (slot < 0) {
            const auto now = Clock::now();
            if (now < nextScan) { gasLevel = brakeLevel = clutchLevel = 0; return keys; }
            nextScan = now + std::chrono::milliseconds(1500);
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
                if (getState(i, &st) != ERROR_SUCCESS) continue;
                slot = static_cast<int>(i); havePrev = false; break;
            }
        }
        if (slot < 0) { gasLevel = brakeLevel = clutchLevel = 0; return keys; }

        const XINPUT_GAMEPAD& g = st.Gamepad;
        if (!havePrev) { prev = g.wButtons; havePrev = true; }    // a button held at connect must be pressed again
        const WORD pressed = static_cast<WORD>(g.wButtons & ~prev);
        gasLevel = trigger(g.bRightTrigger);
        brakeLevel = trigger(g.bLeftTrigger);
        clutchLevel = clutchStick(g.sThumbLY);
        for (const auto& b : buttons) if (pressed & b.bit) keys.push_back(b.key);
        prev = g.wButtons;
        if (!keys.empty() || gasLevel > 0 || brakeLevel > 0 || clutchLevel > 0) activity = true;
        return keys;
    }

private:
    using GetStateFn = DWORD (WINAPI *)(DWORD, XINPUT_STATE*);
    using Clock = std::chrono::steady_clock;
    struct Button { WORD bit; int key; };

    GetStateFn getState = nullptr;
    HMODULE lib = nullptr;
    int slot = -1;
    WORD prev = 0;
    Clock::time_point nextScan{};
    bool havePrev = false, activity = false;
    double gasLevel = 0, brakeLevel = 0, clutchLevel = 0;

    // Controller buttons return the same codes as the keyboard, so section 11 handles one set of actions.
    Button buttons[14] = {
        {XINPUT_GAMEPAD_RIGHT_SHOULDER, 'x'}, {XINPUT_GAMEPAD_LEFT_SHOULDER, 'z'},    // RB/LB: gear up/down
        {XINPUT_GAMEPAD_B, 'g'}, {XINPUT_GAMEPAD_X, 't'}, {XINPUT_GAMEPAD_Y, 'a'},    // automatic, traction, auto-drive
        {XINPUT_GAMEPAD_BACK, 'c'}, {XINPUT_GAMEPAD_START, 'e'}, {XINPUT_GAMEPAD_A, 'k'}, // mic, ignition, cold start
        {XINPUT_GAMEPAD_LEFT_THUMB, ' '}, {XINPUT_GAMEPAD_RIGHT_THUMB, 'r'},           // blip, record
        {XINPUT_GAMEPAD_DPAD_LEFT, KLeft}, {XINPUT_GAMEPAD_DPAD_RIGHT, KRight},        // engine
        {XINPUT_GAMEPAD_DPAD_UP, '+'}, {XINPUT_GAMEPAD_DPAD_DOWN, '-'},                // volume
    };

    static double trigger(BYTE v) {
        return v <= XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 0.0
             : std::min(1.0, static_cast<double>(v - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) / (255 - XINPUT_GAMEPAD_TRIGGER_THRESHOLD));
    }
    // Pulling the left stick down presses the clutch pedal, like a real foot; centred is released.
    static double clutchStick(SHORT y) {
        const double down = -static_cast<double>(y), dz = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE;
        return down <= dz ? 0.0 : std::min(1.0, (down - dz) / (32767.0 - dz));
    }
};
#else
class Gamepad {                                              // XInput is Windows only
public:
    std::vector<int> poll() { return {}; }
    bool connected() const { return false; }
    bool used() const { return false; }
    double gas() const { return 0; }
    double brake() const { return 0; }
    double clutch() const { return 0; }
};
#endif

static std::string bar(double x, int width, double redFrom = 2) {
    static const char* part[8] = {" ", "\u258F", "\u258E", "\u258D", "\u258C", "\u258B", "\u258A", "\u2589"};
    x = clampd(x, 0, 1);
    std::string s; const double cells = x * width; const int full = static_cast<int>(cells);
    for (int i = 0; i < width; ++i) {
        const double u = (i + 0.5) / width;
        s += u > redFrom ? "\x1b[38;5;196m" : (u > redFrom - 0.18 ? "\x1b[38;5;214m" : "\x1b[38;5;78m");
        if (i < full) s += "\u2588";
        else if (i == full) { s += "\x1b[48;5;236m"; s += part[static_cast<int>((cells - full) * 8)]; s += "\x1b[49m"; }
        else s += "\x1b[48;5;236m \x1b[49m";
    }
    return s + "\x1b[0m";
}

// Grey text, with the parts between * in bold.
static std::string styled(const char* text) {
    std::string s = "\x1b[38;5;245m"; bool bold = false;
    for (; *text; ++text) {
        if (*text == '*') { bold = !bold; s += bold ? "\x1b[0;1m" : "\x1b[0;38;5;245m"; }
        else s += *text;
    }
    return s + "\x1b[0m";
}

// Fills from the middle: right when speeding up, left when braking. Full scale is 1.6 g.
static std::string gMeter(double g, int width) {
    const int mid = width / 2, n = static_cast<int>(std::lround(clampd(g / 1.6, -1, 1) * mid));
    std::string s;
    for (int i = 0; i < width; ++i) {
        s += i >= mid && i < mid + n ? "\x1b[48;5;75m" : (i < mid && i >= mid + n ? "\x1b[48;5;214m" : "\x1b[48;5;236m");
        s += i == mid ? "\u258F" : " ";
    }
    return s + "\x1b[0m";
}

// =============================================================================
//  11. THE INTERACTIVE PROGRAM
// =============================================================================

static std::atomic<bool> g_quit{false};

// Times a standing start up to a speed, and braking from it to a stop, in simulated seconds. Below 0 = none.
struct RunTimer {
    double target;                                       // km/h
    double start = -1, stop = -1, metres = -1;           // last results
    double starting = -1, stopping = -1, travelled = 0;  // the run going on now
    double top = 0, was = 0;
    void update(double kmh, double brake, double dt) {
        const double still = 0.5;                        // brakes let go near 0, so it never quite gets there
        if (kmh < still) starting = top = 0;
        else if (starting >= 0) {
            top = std::max(top, kmh);
            if (kmh < top - 5) starting = -1;            // slowed down, so not a run
            else if (kmh >= target) { start = starting + dt * (target - was) / (kmh - was); starting = -1; }
            else starting += dt;
        }
        if (brake < 0.05) stopping = -1;
        else if (was > target && kmh <= target) {
            stopping = dt * (target - kmh) / (was - kmh);
            travelled = stopping * (target + kmh) / 7.2;
        } else if (stopping >= 0) {
            stopping += dt; travelled += dt * (was + kmh) / 7.2;
            if (kmh < still) { stop = stopping; metres = travelled; stopping = -1; }
        }
        was = kmh;
    }
};

// Kept until you clear it or change engines.
struct Readings {
    double braking = 0, acceleration = 0;                // peak g
    RunTimer metric{100}, imperial{60 * 1.609344};
    void update(const Telemetry& t, double dt) {
        braking = std::min(braking, t.g); acceleration = std::max(acceleration, t.g);
        metric.update(t.kmh, t.brake, dt); imperial.update(t.kmh, t.brake, dt);
    }
};

static int runInteractive() {
    const std::vector<EngineSpec> specs = makeEngines();
    Studio studio;

    // The audio thread owns the running engine. The screen thread hands it commands.
    std::mutex mx;                                       // protects the block below, held only briefly
    std::unique_ptr<Engine> incoming, outgoing;
    int cmdShift = 0; bool cmdIgnition = false, cmdCold = false, cmdAuto = false;
    Telemetry shown; std::vector<float> recorded; bool recording = false;
    Readings readings;
    std::atomic<double> thrCmd{0}, brakeCmd{0}, clutchCmd{0}, cpu{0};
    std::atomic<bool> autoOn{false}, autoGear{false}, traction{true}, tooFast{false}, stallOpt{false}, launch{false};

    int current = 0;
    auto running = std::make_unique<Engine>(specs[0]);
    running->start();
    AutoDriver driver;
    double level = 0;

    FillFn fill = [&](float* out, int frames) {
        const auto t0 = std::chrono::steady_clock::now();
        std::unique_ptr<Engine> next;
        {
            std::lock_guard<std::mutex> l(mx);
            if (incoming && !outgoing) next = std::move(incoming);
            if (cmdShift) { if (running->userShift(cmdShift) == Engine::Shift::TooFast) tooFast = true; cmdShift = 0; }
            if (cmdIgnition) { running->toggleIgnition(); cmdIgnition = false; }
            if (cmdCold) { running->coldStart(); cmdCold = false; }
            if (cmdAuto) { cmdAuto = false; driver.reset(); if (!autoOn) running->neutral(); }
        }
        if (autoOn) { running->setStall(false); driver.drive(*running, frames / static_cast<double>(RATE)); }
        else { running->setStall(stallOpt); running->setThrottle(thrCmd); running->setBrake(brakeCmd); running->setClutch(clutchCmd); running->setAutomatic(autoGear); }
        if (launch) {                                     // clutch in until first gear is in
            const Telemetry t = running->telemetry();
            if (!t.launch) running->setClutch(1);
            if (!t.shifting && t.gear != 1) running->shift(t.gear ? -1 : 1);
        }
        running->setTraction(traction);

        const bool changingEngine = next != nullptr;
        if (changingEngine) {                             // fade the old engine out, the new one in
            studio.render(*running, out, frames, 1, 0);
            driver.reset();
            std::swap(running, next);
            std::lock_guard<std::mutex> l(mx);
            outgoing = std::move(next);                   // freed by the screen thread
            level = 0; studio.forget();                   // every engine starts at the same loudness
        } else {
            const double to = std::min(1.0, level + 0.5);
            studio.render(*running, out, frames, level, to); level = to;
        }
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        cpu = cpu * 0.95 + 0.05 * used / (frames / static_cast<double>(RATE));
        std::lock_guard<std::mutex> l(mx);
        shown = running->telemetry();
        if (changingEngine) readings = {};
        readings.update(shown, frames / static_cast<double>(RATE));
        if (recording) recorded.insert(recorded.end(), out, out + frames * 2);
    };

    AudioOut audio; std::string err;
    if (!audio.start(fill, err)) {
        std::fprintf(stderr, "Live sound is not available: %s.\n"
                             "You can still write sound files, for example:\n"
                             "    firing-order --render 1 muscle_v8.wav 30\n", err.c_str());
        return 1;
    }

    Console con; Gamepad pad; WavWriter wav; std::string note, recName;
    double latched = 0, blip = 0; unsigned frame = 0; bool mph = false; Telemetry t;
    auto last = std::chrono::steady_clock::now(), start = last;
    double noteUntil = 0, limitUntil = 0;
    bool padWas = false, padDriving = false, usingPad = false;

    while (!g_quit) {
        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - last).count(), T = std::chrono::duration<double>(now - start).count();
        last = now; blip -= dt;
        auto say = [&](const std::string& s) { note = s; noteUntil = T + 4; };

        std::vector<int> keys = con.poll();
        if (!keys.empty()) usingPad = false;
        for (int k : pad.poll()) keys.push_back(k);
        if (pad.used()) usingPad = true;
        if (pad.connected() != padWas) {
            padWas = pad.connected(); usingPad = padWas;
            say(padWas ? "Controller connected" : "Controller disconnected");
        }
        const double padGas = pad.gas(), padBrake = pad.brake();
        const bool padOnPedals = padGas > 0.02 || padBrake > 0.02;

        int want = current;
        for (int k : keys) {
            if (k >= 'A' && k <= 'Z') k += 32;
            if (k < 128 && std::strchr("ws0123456789 xzeka", k)) launch = false;       // calls off launch control
            if (k == 'q' || k == 3) g_quit = true;
            else if (k == 'w' || k == 's') { if (autoOn) { autoOn = false; say("Auto-drive off, you have the pedals"); } latched = 0; }
            else if (k >= '0' && k <= '9') { latched = k == '0' ? 0 : (k - '0') / 9.0; autoOn = false; }
            else if (k == ' ') { blip = 0.22; autoOn = false; }
            else if (k == KRight || k == 'n') want = (current + 1) % static_cast<int>(specs.size());
            else if (k == KLeft || k == 'p')  want = (current + static_cast<int>(specs.size()) - 1) % static_cast<int>(specs.size());
            else if (k == 'x') { std::lock_guard<std::mutex> l(mx); cmdShift = 1; }
            else if (k == 'z') { std::lock_guard<std::mutex> l(mx); cmdShift = -1; }
            else if (k == 'e') { std::lock_guard<std::mutex> l(mx); cmdIgnition = true; }
            else if (k == 'k') { autoOn = false; latched = 0; say("Cold start: the engine stops first"); std::lock_guard<std::mutex> l(mx); cmdCold = true; }
            else if (k == 'a') { autoOn = !autoOn; latched = 0; std::lock_guard<std::mutex> l(mx); cmdAuto = true; }
            else if ((k == 'g' || k == 't' || k == 'b') && specs[want].propeller) continue;     // no gearbox or wheels
            else if (k == 'b') {                          // holds both pedals, then lets go of the brake
                if (launch) { launch = false; latched = 1; say("Full gas until you press W, S or 0-9"); }
                else if (!t.running) say("Launch control needs a running engine");
                else if (t.kmh > 3) say("Launch control starts from a standstill: stop first");
                else { autoOn = false; latched = noteUntil = 0; launch = true; }
            }
            else if (k == 'u') mph = !mph;
            else if (k == 8 || k == 127) { say("Peaks and times cleared"); std::lock_guard<std::mutex> l(mx); readings = {}; }     // Backspace
            else if (k == 'g') { autoGear = !autoGear; say(autoGear ? "Automatic gearbox: just use the gas and brake" : usingPad ? "Manual gearbox: X/Z or RB/LB shift up/down" : "Manual gearbox: X/Z shift up/down"); }
            else if (k == 't') { traction = !traction; say(traction ? "Traction control on" : "Traction control off: expect wheelspin"); }
            else if (k == 'l') { stallOpt = !stallOpt; say(stallOpt ? "Stalling on: let the clutch out at idle to stall" : "Stalling off: clutch launch assist on"); }
            else if (k == 'c') studio.mic = (studio.mic + 1) % 3;
            else if (k == '+' || k == '=') studio.volume = std::min(1.5, studio.volume + 0.1);
            else if (k == '-') studio.volume = std::max(0.0, studio.volume - 0.1);
            else if (k == 'r') {
                if (!wav.active()) {
                    int n = 0; std::error_code ec;
                    do recName = fileName(specs[want].name) + "_recording_" + std::to_string(++n) + ".wav"; while (std::filesystem::exists(recName, ec));
                    if (wav.open(recName)) { std::lock_guard<std::mutex> l(mx); recorded.clear(); recording = true; say("Recording to " + recName); }
                    else say("Could not create a file in this folder");
                } else {
                    std::vector<float> rest; { std::lock_guard<std::mutex> l(mx); recording = false; rest.swap(recorded); }
                    wav.write(rest.data(), rest.size()); wav.close(); say("Recording saved: " + recName);
                }
            }
        }
        if (padOnPedals && !padDriving) {
            latched = 0; launch = false;
            if (autoOn) { autoOn = false; say("Auto-drive off, you have the pedals"); }
        }
        padDriving = padOnPedals;
        if (want != current) {
            current = want; latched = 0; launch = false;
            auto e = std::make_unique<Engine>(specs[current]); e->setCold(0); e->start();     // K plays the cold start
            std::lock_guard<std::mutex> l(mx); incoming = std::move(e);
        }
        thrCmd = std::max({con.gasLevel(), padGas, latched, blip > 0 ? 0.85 : 0.0, launch ? 1.0 : 0.0});
        brakeCmd = std::max(con.braking || launch ? 0.85 : 0.0, padBrake);
        clutchCmd = std::max(con.clutch ? 1.0 : 0.0, pad.clutch());
        if (tooFast.exchange(false)) say("Too fast for that gear: it would over-rev the engine");

        Readings seen; std::vector<float> rec; std::unique_ptr<Engine> dead; bool isRec;
        { std::lock_guard<std::mutex> l(mx); t = shown; seen = readings; rec.swap(recorded); dead = std::move(outgoing); isRec = recording; }
        dead.reset();
        if (t.limiter) limitUntil = T + 0.2;                      // the limiter cuts in bursts
        if (wav.active() && !rec.empty()) wav.write(rec.data(), rec.size());

        std::this_thread::sleep_for(std::chrono::milliseconds(8));          // read keys often, draw less often
        if (++frame % 4) continue;

        // ---- draw ------------------------------------------------------------
        if (Console::tooSmall()) { screenWrite("\x1b[HMake this window at least 80 x 24\x1b[K\x1b[J"); continue; }
        const EngineSpec& s = specs[current];
        std::string o = "\x1b[H"; char line[320];
        auto put = [&](const std::string& x) { o += x + "\x1b[K\r\n"; };
        constexpr int rows = 5, perPage = 3 * rows;
        const int count = static_cast<int>(specs.size()), page = current / perPage;
        const std::string pageNote = "page " + std::to_string(page + 1) + " of " + std::to_string((count - 1) / perPage + 1);
        std::snprintf(line, sizeof line, "*  FIRING ORDER*   simulated live, no samples%35s", pageNote.c_str());
        put(styled(line));
        for (int r = 0; r < rows; ++r) {
            std::string x = " ";
            for (int c = 0; c < 3; ++c) {
                const int i = page * perPage + r + c * rows; if (i >= count) break;
                std::snprintf(line, sizeof line, i == current ? "\x1b[48;5;25;97m %2d %-20.20s \x1b[0m" : "\x1b[38;5;250m %2d %-20.20s \x1b[0m", i + 1, specs[i].name.c_str());
                x += " "; x += line;
            }
            put(x);
        }
        put("");
        put("  \x1b[38;5;245m" + s.blurb + "\x1b[0m");
        const double scale = s.redline * 1.08;
        const bool shiftNow = t.gear > 0 && t.gear < s.gears && t.rpm > s.redline * 0.93;
        std::snprintf(line, sizeof line, "  *%6.0f* rpm  ", t.rpm);
        put(styled(line) + bar(t.rpm / scale, 54, 1 / 1.08 - 0.03) +
            (T < limitUntil ? " \x1b[1;38;5;196mLIMIT\x1b[0m" : shiftNow ? " \x1b[1;38;5;78m\u25B2 SHIFT\x1b[0m" : ""));
        auto displayG = [](double g) { return std::fabs(g) < 0.005 ? 0.0 : g; };
        std::snprintf(line, sizeof line, "  *%+6.2f* g    ", displayG(t.g));
        const std::string meter = styled(line) + gMeter(t.g, 46);
        std::snprintf(line, sizeof line, "  peak *%5.2f* *%+.2f*", displayG(seen.braking), seen.acceleration);
        put(meter + styled(line));
        put(styled("  gas         ") + bar(t.throttle, 26) + styled("   brake ") + bar(t.brake, 12) + styled("   clutch ") + bar(1 - t.clutch, 8));
        put("");
        std::string g = s.propeller ? "prop" : (t.gear == 0 ? "N" : std::to_string(t.gear));
        auto whole = [](double v) { return std::round(v) + 0.0; };   // never "-0"
        std::snprintf(line, sizeof line, "  gear *%-4s*     *%3.0f* %-4s     *%4.0f* kW     *%5.0f* Nm     manifold *%4.2f* bar",
                      g.c_str(), whole(mph ? t.kmh / 1.609344 : t.kmh), mph ? "mph" : "km/h", whole(t.kw), whole(t.nm), t.map * 1.013);
        put(styled(line));
        const RunTimer& run = mph ? seen.imperial : seen.metric;
        auto timed = [](double now, double last, const char* fmt) {                 // amber while it counts
            char v[24] = "   --"; const bool live = now > 0;
            if (live || last >= 0) std::snprintf(v, sizeof v, fmt, live ? now : last);
            return (live ? "\x1b[1;38;5;214m" : "\x1b[1m") + std::string(v) + "\x1b[0m";
        };
        const double unit = mph ? 3.28084 : 1;                                      // feet or metres
        put(styled(mph ? "  0-60 mph    " : "  0-100 km/h  ") + timed(run.starting, run.start, "%5.2f") +
            styled(mph ? " s          60-0 mph    " : " s          100-0 km/h  ") + timed(run.stopping, run.stop, "%5.2f") + styled(" s  ") +
            timed(run.stopping > 0 ? run.travelled * unit : -1, run.metres * unit, "%5.1f") + styled(mph ? " ft" : " m"));
        std::snprintf(line, sizeof line, "  \x1b[38;5;245mgearbox\x1b[0m %s  \x1b[38;5;245mtraction\x1b[0m %s  \x1b[38;5;245mstalling\x1b[0m %s  \x1b[38;5;245mmic\x1b[0m %s  \x1b[38;5;245mvolume\x1b[0m %.0f%%",
                      s.propeller ? "none" : (autoOn ? "auto-drive" : autoGear ? "automatic" : "manual"), traction ? "on" : "off", stallOpt ? "on" : "off", micName(studio.mic), studio.volume * 100);
        put(line);
        const char* doing = launch ? "\x1b[1;38;5;214mlaunch control: press B again to go\x1b[0m"
                          : t.launch ? "\x1b[1;38;5;214mlaunch control: let go of the brake\x1b[0m"
                          : std::fabs(t.slip) > 0.3 && t.kmh > 1 ? (t.slip > 0 ? "\x1b[1;38;5;196mwheelspin\x1b[0m" : "\x1b[1;38;5;196mwheels locking\x1b[0m")
                          : t.traction ? "\x1b[38;5;214mtraction control\x1b[0m"
                          : t.clutchSlip ? "\x1b[38;5;245mclutch slipping\x1b[0m" : "";
        std::snprintf(line, sizeof line, "  %s  %s  %s", t.running ? "\x1b[38;5;78mengine running\x1b[0m" : t.starting ? "\x1b[38;5;214mengine starting\x1b[0m" : usingPad ? "\x1b[38;5;214mengine off (E or Start to start)\x1b[0m" : "\x1b[38;5;214mengine off (E to start)\x1b[0m",
                      isRec ? "\x1b[38;5;196m\u25CF recording\x1b[0m " : "", doing);
        put(line);
        put("");
        if (usingPad) {
            put("  \x1b[1mRT\x1b[0m gas  \x1b[1mLT\x1b[0m brake  \x1b[1mRB\x1b[0m/\x1b[1mLB\x1b[0m gear up/down  \x1b[1mLS down\x1b[0m clutch  \x1b[1mD-pad L/R\x1b[0m engine");
            put("  \x1b[1mB\x1b[0m automatic gearbox  \x1b[1mX\x1b[0m traction control  \x1b[1mY\x1b[0m auto-drive  \x1b[1mL3\x1b[0m blip  \x1b[1mA\x1b[0m cold start");
            put("  \x1b[1mStart\x1b[0m ignition  \x1b[1mBack\x1b[0m mic  \x1b[1mR3\x1b[0m record  \x1b[1mD-pad U/D\x1b[0m volume  \x1b[1mQ\x1b[0m quit");
            put("  Keyboard: \x1b[1mB\x1b[0m launch control  \x1b[1mU\x1b[0m km/h or mph  \x1b[1mBackspace\x1b[0m clear peaks and times");
        } else {
            put("  \x1b[1mW\x1b[0m/\u2191 gas  \x1b[1mS\x1b[0m/\u2193 brake  \x1b[1mV\x1b[0m clutch  \x1b[1mSpace\x1b[0m blip  \x1b[1m0-9\x1b[0m hold throttle  \x1b[1mX\x1b[0m/\x1b[1mZ\x1b[0m gear up/down");
            put("  \x1b[1mB\x1b[0m launch control  \x1b[1mG\x1b[0m automatic gearbox  \x1b[1mT\x1b[0m traction control  \x1b[1mL\x1b[0m stalling");
            put("  \x1b[1m\u2190 \u2192\x1b[0m engine  \x1b[1mE\x1b[0m ignition  \x1b[1mK\x1b[0m cold start  \x1b[1mA\x1b[0m auto-drive  \x1b[1mU\x1b[0m km/h or mph");
            put("  \x1b[1mC\x1b[0m mic  \x1b[1m+/-\x1b[0m volume  \x1b[1mR\x1b[0m record  \x1b[1mBackspace\x1b[0m clear peaks and times  \x1b[1mQ\x1b[0m quit");
        }
        std::string warn = cpu > 0.9 ? "This computer cannot keep up; build with optimisation (-O2)" : "";
        o += "  \x1b[38;5;214m" + (T < noteUntil ? note : warn) + "\x1b[0m\x1b[K\x1b[J";
        screenWrite(o);
    }
    audio.stop();
    if (wav.active()) { wav.write(recorded.data(), recorded.size()); wav.close(); }
    return 0;
}

// =============================================================================
//  12. MAIN
// =============================================================================

// Holds an engine from outside with 60 updates a second, like a game does: the speed must follow without steps.
static bool holdTest(const EngineSpec& s) {
    Engine e(s, false); Studio st; e.warmStart();
    const double from = 0.5 * s.redline, to = 0.8 * s.redline;
    e.hold(from, 0.8);
    std::vector<float> buf(40 * 2); double last = from, step = 0; bool finite = true;
    for (int i = 0; i < 60 * 20; ++i) {                                      // one second, 20 looks at the speed per update
        if (i % 20 == 0) e.hold(from + (to - from) * (i / 20 + 1) / 60, 0.8, false, true, 1.0 / 60);
        st.render(e, buf.data(), 40);
        step = std::max(step, std::fabs(e.rpm() - last)); last = e.rpm();
        for (float x : buf) if (!std::isfinite(x)) finite = false;
    }
    return finite && std::fabs(last - to) < 0.001 * to && step < 1.5 * (to - from) / (60 * 20);
}

// Runs every engine through a start, an idle and full throttle, and checks the results.
static int selfTest(const std::vector<EngineSpec>& specs) {
    int failed = 0;
    for (const EngineSpec& s : specs) {
        Engine e(s); Studio st; e.start();
        std::vector<float> buf(512 * 2);
        double idle = 0, top = 0, power = 0; int idleBlocks = 0; bool finite = true;
        const int perSecond = RATE / 512;
        for (int b = 0; b < 15 * perSecond; ++b) {
            if (b == 11 * perSecond) e.setThrottle(1);
            st.render(e, buf.data(), 512);
            if (b >= 7 * perSecond && b < 11 * perSecond) { idle += e.rpm(); ++idleBlocks; }
            if (b >= 11 * perSecond) for (float x : buf) power += static_cast<double>(x) * x;
            top = std::max(top, e.rpm());
            for (float x : buf) if (!std::isfinite(x) || std::fabs(x) > 1.0f) finite = false;
        }
        idle /= idleBlocks;
        const double rms = std::sqrt(power / (4.0 * perSecond * 512 * 2));
        const bool ok = finite && std::fabs(idle - s.idle) < 0.12 * s.idle && rms > 0.03
                        && top > s.redline * (s.propeller ? 0.80 : 0.95) && top < s.redline * 1.05 && holdTest(s);
        if (!ok) ++failed;
        std::printf("%-4s %-22s idle %5.0f (target %5.0f)   top %6.0f (redline %6.0f)   loudness %.2f\n",
                    ok ? "ok" : "FAIL", s.name.c_str(), idle, s.idle, top, s.redline, rms);
    }
    std::printf("%s\n", failed ? "Some engines failed." : "All engines passed.");
    return failed ? 1 : 0;
}

// The whole argument as a number from lo to hi. `digits` lists the characters allowed.
static bool number(const char* a, const char* digits, double lo, double hi, double& out) {
    if (!*a || a[std::strspn(a, digits)]) return false;
    char* end = nullptr; out = std::strtod(a, &end);
    return !*end && out >= lo && out <= hi;
}

static int usage(int code) {
    std::puts("firing-order                                   live, interactive\n"
              "firing-order --list                            list the engines\n"
              "firing-order --render <n> <file.wav> [sec] [mic]    write one engine (mic: 0 outside, 1 engine bay, 2 cabin)\n"
              "firing-order --render-all <folder> [sec]       write every engine\n"
              "firing-order --test                            check every engine on this computer\n"
              "firing-order --version");
    return code;
}

int main(int argc, char** argv) {
    flushDenormals();
#if defined(_WIN32)
    SetConsoleOutputCP(65001);
#else
    signal(SIGINT, [](int) { g_quit = true; }); signal(SIGTERM, [](int) { g_quit = true; });
#endif
    if (argc < 2) return runInteractive();
    const std::string cmd = argv[1];
    const auto specs = makeEngines();
    if (cmd == "--list") {
        for (size_t i = 0; i < specs.size(); ++i) std::printf("%2zu  %-22s %s\n", i + 1, specs[i].name.c_str(), specs[i].blurb.c_str());
        return 0;
    }
    auto badSeconds = [](const char* a, double& sec) {
        if (number(a, "0123456789.", 0.5, 3600, sec)) return false;
        std::fprintf(stderr, "Seconds must be 0.5 to 3600\n"); return true;
    };
    if ((cmd == "--render" || cmd == "--trace") && argc >= 4) {
        double n = 0, sec = 30, mic = 0;
        if (!number(argv[2], "0123456789", 1, static_cast<double>(specs.size()), n)) { std::fprintf(stderr, "Engine number must be 1 to %zu\n", specs.size()); return 1; }
        if (argc > 4 && badSeconds(argv[4], sec)) return 1;
        if (argc > 5 && !number(argv[5], "0123456789", 0, 2, mic)) { std::fprintf(stderr, "Mic must be 0 to 2\n"); return 1; }
        return renderFile(specs[static_cast<size_t>(n) - 1], argv[3], sec, static_cast<int>(mic), cmd == "--trace") ? 0 : 1;
    }
    if (cmd == "--render-all" && argc >= 3) {
        double sec = 30;
        if (argc > 3 && badSeconds(argv[3], sec)) return 1;
        std::error_code ec; std::filesystem::create_directories(argv[2], ec);     // a failure shows up when writing
        for (size_t i = 0; i < specs.size(); ++i) {
            char num[24]; std::snprintf(num, sizeof num, "%02d_", static_cast<int>(i + 1));
            if (!renderFile(specs[i], std::string(argv[2]) + "/" + num + fileName(specs[i].name) + ".wav", sec)) return 1;
        }
        return 0;
    }
    if (cmd == "--test") return selfTest(specs);
    if (cmd == "--version") { std::puts("firing-order 1.5.0"); return 0; }
    return usage(cmd == "--help" || cmd == "-h" ? 0 : 1);
}
#endif  // FIRING_ORDER_NO_APP
