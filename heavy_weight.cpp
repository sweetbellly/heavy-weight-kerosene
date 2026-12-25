// Heavy Weight: a Kerosene addon (GTA VI, Xbox Series build 1.0.2.1 under larp / Vodka) that extends the game's four
// body-fat levels to eighteen stages for Lucia and Jason.
//
//   17..14 Min, Low 1-3         blended from vanilla Low to the body at Min: the player's own (Edit Min Fat), else the default one
//   0 Low 4      vanilla Low
//   1 Medium 1   vanilla Medium
//   2 Medium 2   vanilla High
//   3 Medium 3   vanilla Max
//   4..12 Chubby 1-4, High 1-5   blended from vanilla Max to the body at Max, 1/10 per stage
//   13    Max                    the body at Max: the player's own (Edit Max Fat), else the default one
//
// The shape files are Kerosene Body Shape files (bodyshape.ini format): "<who>.body.<slider>=<percent>" and
// "<who>.base.<id>=<value>". A control's value there is clamp(base + percent / 100), as Kerosene writes it.
//
// Stages are kept per save slot (the layer's save files are watched), twins of the body (the wardrobe's preview ped)
// are shaped too, and the Fitness app shows the stage.
//
// How the stage moves: stage = vanilla level + extra. The vanilla level is the fitness script's own record (script
// 000069: the character object's field 72 holds it; +8 the fat level, +12 the change pending for the night), found in
// memory in the background. At night the script adds the pending step to the level and reports it with
// STATS::_STAT_HUMAN_ATTRIBUTE_CHANGED before it sets the body from the level; that report is hooked, so:
//   any gain         the game's own, up to its Max; with extra < 0 (below Low): the level is put back, extra + 1
//   any loss         with extra > 0: the level is put back, extra - 1; with extra 0 the game's own loss
// At Max the game counts calories but allows no surplus (a flag in its table) and has no step for the night: the flag is
// taken away, and a night with a surplus is seen by the calories it clears: extra + 1 (calTick). So up to Max the game is in
// charge; from there on it stays at Max and the stages go on above it. Low is the same the other way round: extra - 1, to Min.
//
// Body controls (game build 1.0.2.1): the method and addresses are those of Kerosene's Body Shape (src/bodyshape.cpp),
// which credits the Modmee Character Editor and the research of KLVS and Z-ROX (GPL-3.0-or-later).
#define NOMINMAX
#ifndef WS_ID
#define WS_ID "heavy-weight"  // the addon's id and its data folder's name; never changed again: settings live there
#endif
#include "kerosene_addon.h"
#include "natives.h"

#include <windows.h>
#include <intrin.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <array>
#include <atomic>

namespace {

const KeroseneApiV1* g_api = nullptr;
void* C() { return g_api->context; }
void logf(const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (g_api) g_api->log(C(), KEROSENE_LOG_INFO, b);
}
void notifyf(const char* fmt, ...) {
    char b[256];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (g_api) g_api->notify(C(), b);
}


// ============================================================================================
//  Stages
// ============================================================================================
// Up from the game's Low: 0..13. Below it: 14..17, the further down the higher (Low 3 .. Min).
constexpr int kStages = 14, kVanillaMax = 3, kLows = 4, kAllStages = kStages + kLows, kLowest = kAllStages - 1;
const char* const kStageName[kAllStages] = {"Low 4",    "Medium 1", "Medium 2", "Medium 3", "Chubby 1", "Chubby 2", "Chubby 3",
                                         "Chubby 4", "High 1",   "High 2",   "High 3",   "High 4",   "High 5",   "Max",
                                         "Low 3",    "Low 2",    "Low 1",    "Min"};
bool overMax(int stage) { return stage > kVanillaMax && stage < kStages; }
int gameLevel(int stage) { return stage >= kStages ? 0 : std::min(stage, int(kVanillaMax)); }  // the game's own level under a stage
float lowPart(int stage) { return stage >= kStages ? float(stage - kStages + 1) / float(kLows) : 0.f; }  // from the game's Low (0) to Min (1)
int stageOrder(int i) { return i < kLows ? kLowest - i : i - kLows; }        // the i-th from the thinnest on
int stagePlace(int stage) { return stage >= kStages ? kLowest - stage : stage + kLows; }
const char* const kVanillaName[4] = {"Low", "Medium", "High", "Max"};

// ============================================================================================
//  Body controls (same table as Kerosene's Body Shape)
// ============================================================================================
enum Kind { K_SHAPE = 0, K_FAT = 1, K_MUSCLE = 2 };
struct Control { const char* key; uint32_t more, less; int kind; };
const Control kControls[] = {
    {"chest_fat", 0xFBC18785u, 0x47164EB7u, K_FAT},       {"chest_muscle", 0xF8CA1901u, 0, K_MUSCLE},
    {"breast_size", 0x377B0101u, 0x48F90678u, K_SHAPE},   {"breast_height", 0xF9BC636Eu, 0x12B6DD5Fu, K_SHAPE},
    {"breast_spacing", 0xB3E7142Fu, 0x36C800C8u, K_SHAPE}, {"breast_round", 0x8A7D0C78u, 0xB2EFCB7Fu, K_SHAPE},
    {"cleavage", 0xF9DC7B4Cu, 0xC7717EDFu, K_SHAPE},      {"chest_height", 0xA064C82Bu, 0x9B89A2B0u, K_SHAPE},
    {"belly_fat", 0xEFC858C0u, 0x74A5940Eu, K_FAT},       {"belly_muscle", 0x860A629Au, 0, K_MUSCLE},
    {"belly_round", 0xA1AEDE2Au, 0, K_SHAPE},             {"love_handles", 0xB0C81E7Fu, 0x9FFEC641u, K_FAT},
    {"love_handles_muscle", 0x3F088CD7u, 0, K_MUSCLE},    {"hip_fat", 0x0978BF99u, 0x596B89F1u, K_FAT},
    {"hip_muscle", 0xFC1AAED3u, 0, K_MUSCLE},             {"hip_width", 0x6C83D62Bu, 0, K_SHAPE},
    {"hip_height", 0xA64A2B22u, 0xEE16A69Cu, K_SHAPE},    {"butt_fat", 0xB65F7951u, 0x1D70BFC2u, K_FAT},
    {"butt_muscle", 0x2267FEEBu, 0, K_MUSCLE},            {"butt_size", 0x5A502AE2u, 0, K_SHAPE},
    {"thigh_fat", 0x525A6395u, 0x7636CA63u, K_FAT},       {"thigh_muscle", 0x9E37DC2Eu, 0, K_MUSCLE},
    {"calf_fat", 0x4C92B04Au, 0xB3925C52u, K_FAT},        {"calf_muscle", 0x798AA11Fu, 0, K_MUSCLE},
    {"shoulder_fat", 0x6D8264CAu, 0xFB039566u, K_FAT},    {"shoulder_muscle", 0xAB82DA7Bu, 0, K_MUSCLE},
    {"upper_arm_fat", 0xC8A41369u, 0x5A7029E5u, K_FAT},   {"upper_arm_muscle", 0x37657A6Bu, 0, K_MUSCLE},
    {"biceps", 0xC0FD5915u, 0, K_MUSCLE},                 {"triceps", 0xA981E727u, 0, K_MUSCLE},
    {"forearm_fat", 0x7E5F130Bu, 0x49C5AC98u, K_FAT},     {"forearm_muscle", 0x33C4E1EAu, 0, K_MUSCLE},
    {"back_fat", 0x722B3991u, 0xE79422CFu, K_FAT},        {"back_muscle", 0x083E8443u, 0, K_MUSCLE},
    {"neck_fat", 0x334633C1u, 0xEFC4DBFFu, K_FAT},        {"neck_muscle", 0x97D111CFu, 0, K_MUSCLE},
};
constexpr int NC = int(sizeof kControls / sizeof kControls[0]);
constexpr float kCtlMin = -0.5f, kCtlMax = 3.f;  // the game takes any number; room for 200 % on top of the largest own value

int kindOf(uint32_t id) {
    for (const Control& c : kControls)
        if (c.more == id || (c.less && c.less == id)) return c.kind;
    return -1;
}
bool isOurs(uint32_t id) { return kindOf(id) >= 0; }
float clampCtl(float v) { return std::min(kCtlMax, std::max(kCtlMin, v)); }
float lerp(float a, float b, float t) { return a + (b - a) * t; }

using Vec = std::map<uint32_t, float>;

// How fat a body is: the mean of (more - less) over the fat controls present.
float fatIndex(const Vec& v) {
    float sum = 0;
    int n = 0;
    for (const Control& c : kControls) {
        if (c.kind != K_FAT) continue;
        auto m = v.find(c.more);
        if (m == v.end()) continue;
        float x = m->second;
        auto l = v.find(c.less);
        if (l != v.end()) x -= l->second;
        sum += x, ++n;
    }
    return n ? sum / n : 0.f;
}
Vec fatOnly(const Vec& v) {
    Vec o;
    for (auto& kv : v)
        if (kindOf(kv.first) == K_FAT) o[kv.first] = kv.second;
    return o;
}

// ============================================================================================
//  Files
// ============================================================================================
std::string g_dir;  // our data folder, with a closing backslash

std::map<std::string, std::string> readIni(const std::string& path, bool* ok = nullptr) {
    std::map<std::string, std::string> kv;
    std::ifstream f(path);
    if (ok) *ok = bool(f);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t e = line.find('=');
        if (e == std::string::npos) continue;
        kv[line.substr(0, e)] = line.substr(e + 1);
    }
    return kv;
}

// The face.* rows of a shape file: how much of each of our own fat shapes of the face, percent (namespace face).
const char* const kFacePart[] = {"cheeks", "jaw", "chin"};
constexpr int NF = 3;
constexpr float kFaceMost = 200.f;
using Face = std::array<float, NF>;

// A shape file (rows as in Kerosene's Body Shape files) for one character: the absolute control values it gives, and its deltas (abs - base).
// Of Kerosene's Clothes Fit rows only fit.shoulder_w (centimetres) is used; clothes follow the body by themselves.
// fit.arms_out (degrees) is ours: hanging arms held away from the body.
// fit.arm_gap (centimetres, -10 to 15): arms pushed softly off the skin of hips, butt and thighs, this far at least; 0: they touch.
// fit.arm_gap_no_muscle: the same at Muscle Low; not given, fit.arm_gap goes for both. Up to 0.26.2 there were fit.hips_gap and
// fit.hips_gap_no_muscle, from the clothes' bones, up to 18 cm outside a wide hip: their numbers mean nothing here (oldGap).
// stats.weight: pounds, for the pause menu's page.
// physics.belly (percent), physics.belly_soft, physics.belly_rest (0-100): how the belly swings.
constexpr float kShoulderMax = 10.f, kArmsOutMax = 30.f, kBellyMax = 200.f;
constexpr float kNoGap = -1000.f;  // (not given: no push)
// The body the files' percentages go on: Lucia's and Jason's own control values in the game (1.0.2.1). Up to 0.25.0 each file had them
// as base.<id> rows, the same ones: not read any more.
struct BaseRow { uint32_t id; float v; };
const BaseRow kBaseJason[] = {
    {0x083E8443u, 0.75f}, {0x0978BF99u, 0.0f}, {0x12B6DD5Fu, 0.0f}, {0x1D70BFC2u, 0.0f}, {0x2267FEEBu, 0.0f}, {0x334633C1u, 0.0f},
    {0x33C4E1EAu, 0.4f}, {0x36C800C8u, 0.05f}, {0x37657A6Bu, 0.3f}, {0x377B0101u, 0.7f}, {0x3F088CD7u, 0.0f}, {0x47164EB7u, 0.0f},
    {0x48F90678u, 0.0f}, {0x49C5AC98u, 0.0f}, {0x4C92B04Au, 0.0f}, {0x525A6395u, 0.0f}, {0x596B89F1u, 0.0f}, {0x5A502AE2u, 0.2f},
    {0x5A7029E5u, 0.09f}, {0x6D8264CAu, 0.0f}, {0x722B3991u, 0.0f}, {0x74A5940Eu, 0.0f}, {0x7636CA63u, 0.14f}, {0x798AA11Fu, 0.0f},
    {0x7E5F130Bu, 0.0f}, {0x860A629Au, 0.2f}, {0x97D111CFu, 0.6f}, {0x9B89A2B0u, 0.1f}, {0x9E37DC2Eu, 0.03f}, {0x9FFEC641u, 0.24f},
    {0xA064C82Bu, 0.0f}, {0xA1AEDE2Au, 0.0f}, {0xA64A2B22u, 0.0f}, {0xA981E727u, 0.25f}, {0xAB82DA7Bu, 0.57f}, {0xB0C81E7Fu, 0.0f},
    {0xB3925C52u, 0.0f}, {0xB3E7142Fu, 0.0f}, {0xB65F7951u, 0.0f}, {0xC0FD5915u, 0.86f}, {0xC7717EDFu, 0.0f}, {0xC8A41369u, 0.0f},
    {0xE79422CFu, 0.26f}, {0xEE16A69Cu, 0.0f}, {0xEFC4DBFFu, 0.0f}, {0xEFC858C0u, 0.08f}, {0xF8CA1901u, 0.08f}, {0xF9BC636Eu, 0.0f},
    {0xF9DC7B4Cu, 0.0f}, {0xFB039566u, 0.0f}, {0xFBC18785u, 0.0f}, {0xFC1AAED3u, 0.0f}};
const BaseRow kBaseLucia[] = {
    {0x083E8443u, 0.0f}, {0x0978BF99u, 0.55f}, {0x12B6DD5Fu, 0.13f}, {0x1D70BFC2u, 0.0f}, {0x2267FEEBu, 0.03f}, {0x334633C1u, 0.3f},
    {0x33C4E1EAu, 0.0f}, {0x36C800C8u, 0.0f}, {0x37657A6Bu, 0.0f}, {0x377B0101u, 0.0f}, {0x3F088CD7u, 0.0f}, {0x47164EB7u, 0.0f},
    {0x48F90678u, 0.0f}, {0x49C5AC98u, 0.0f}, {0x4C92B04Au, 0.35f}, {0x525A6395u, 0.55f}, {0x596B89F1u, 0.0f}, {0x5A502AE2u, 0.0f},
    {0x5A7029E5u, 0.0f}, {0x6C83D62Bu, 0.0f}, {0x6D8264CAu, 0.25f}, {0x722B3991u, 0.25f}, {0x74A5940Eu, 0.0f}, {0x7636CA63u, 0.0f},
    {0x798AA11Fu, 0.0f}, {0x7E5F130Bu, 0.25f}, {0x860A629Au, 0.0f}, {0x8A7D0C78u, 0.0f}, {0x97D111CFu, 0.0f}, {0x9B89A2B0u, 0.0f},
    {0x9E37DC2Eu, 0.0f}, {0x9FFEC641u, 0.0f}, {0xA064C82Bu, 0.0f}, {0xA1AEDE2Au, 0.0f}, {0xA64A2B22u, 0.0f}, {0xA981E727u, 0.0f},
    {0xAB82DA7Bu, 0.0f}, {0xB0C81E7Fu, 0.3f}, {0xB3925C52u, 0.0f}, {0xB3E7142Fu, 0.0f}, {0xB65F7951u, 0.6f}, {0xC8A41369u, 0.25f},
    {0xE79422CFu, 0.0f}, {0xEE16A69Cu, 0.0f}, {0xEFC4DBFFu, 0.0f}, {0xEFC858C0u, 0.4f}, {0xF8CA1901u, 0.0f}, {0xF9BC636Eu, 0.0f},
    {0xFB039566u, 0.0f}, {0xFBC18785u, 0.24f}, {0xFC1AAED3u, 0.0f}};
struct BellyMove { float swing = 0, soft = 50.f, rest = 50.f; };
struct ShapeFile {
    bool ok = false;
    Vec abs, delta;
    float shoulder = 0;  // shoulder width, centimetres
    float armsOut = 0;   // hanging arms turned out, degrees
    float hipsGap[2] = {kNoGap, kNoGap};  // the arms are pushed off the hips: the gap kept, centimetres; at Muscle Low, above it
    BellyMove belly;
    float weight = 0;    // pounds; 0: not given
    Face face{};
};
enum Who { JASON = 0, LUCIA = 1 };
const char* whoKey(int w) { return w == JASON ? "jason" : "lucia"; }
const char* whoName(int w) { return w == JASON ? "Jason" : "Lucia"; }

// ---- a body's values ----------------------------------------------------------------------------------------------
// By the files' names without the character: body.* (percent), face.*, fit.*, physics.*, stats.weight. Kept as they are written
// and shown; compile() makes the shape of them.
using Vals = std::map<std::string, float>;
float baseOf(int who, uint32_t id) {
    if (who == JASON) { for (const BaseRow& b : kBaseJason) if (b.id == id) return b.v; }
    else for (const BaseRow& b : kBaseLucia) if (b.id == id) return b.v;
    return 0.f;
}
Vec baseVec(int who) {
    Vec v;
    if (who == JASON) for (const BaseRow& b : kBaseJason) v[b.id] = b.v;
    else for (const BaseRow& b : kBaseLucia) v[b.id] = b.v;
    return v;
}
bool hasControl(int who, const Control& c) { return baseVec(who).count(c.more) != 0; }
// How far a control goes, percent.
void controlRange(int who, const Control& c, int& lo, int& hi) {
    hi = 200;
    lo = c.less ? -100 : -std::min(100, int(std::lround((baseOf(who, c.more) - kCtlMin) * 100)));
}
// Up to 0.26.0 no control got past 1.5, so a file could ask for more than it got: what it showed is what it means.
void oldCap(Vals& v, int who) {
    for (const Control& c : kControls)
        if (auto it = v.find(std::string("body.") + c.key); it != v.end()) it->second = std::min(it->second, float(std::lround((1.5f - baseOf(who, c.more)) * 100)));
}
constexpr float kGapLeast = -10.f, kGapOff = kGapLeast - 1.f, kGapUsual = 0.f;  // the lowest arm gap (centimetres), what stands for no push, and what files from before it get
struct ValRow { const char* key; float lo, hi; };
const ValRow kValRows[] = {{"face.cheeks", -kFaceMost, kFaceMost}, {"face.jaw", -kFaceMost, kFaceMost}, {"face.chin", -kFaceMost, kFaceMost},
                           {"fit.shoulder_w", 0, kShoulderMax}, {"fit.arms_out", 0, kArmsOutMax}, {"fit.arm_gap", kGapLeast, 15}, {"fit.arm_gap_no_muscle", kGapLeast, 15},
                           {"physics.belly", 0, kBellyMax}, {"physics.belly_soft", 0, 100}, {"physics.belly_rest", 0, 100}, {"stats.weight", 0, 2000}, {"mix.less_fat", 0, 100}, {"skin.steroids_from", 5, 12}, {"skin.fat_map", 0, 5}, {"skin.fat_from", 5, 12}, {"skin.fat_map2", 0, 5}, {"skin.fat_from2", 5, 12}};
float valOf(const Vals& v, const std::string& key, float none = 0.f) { auto it = v.find(key); return it != v.end() ? it->second : none; }
// The rows of one character in a file, what isn't ours left out, each in its range. Empty: the file has none of theirs.
Vals readVals(const std::map<std::string, std::string>& kv, int who, bool muscle = false) {
    const std::string p = std::string(whoKey(who)) + ".";
    Vals out;
    auto take = [&](const std::string& key, float lo, float hi) {
        auto it = kv.find(p + key);
        const float v = it != kv.end() ? strtof(it->second.c_str(), nullptr) : NAN;
        if (std::isfinite(v)) out[key] = v == kGapOff && lo == kGapLeast ? v : std::min(hi, std::max(lo, v));
    };
    for (const Control& c : kControls) {
        int lo, hi;
        controlRange(who, c, lo, hi);
        if (muscle) lo = -100;
        take(std::string("body.") + c.key, float(lo), float(hi));
    }
    for (const ValRow& r : kValRows) take(r.key, r.lo, r.hi);
    if (!out.count("fit.arm_gap") && !out.count("fit.arm_gap_no_muscle"))  // a file from before: pushed or not, as it was (off was -16, then -41)
        for (const char* m : {"", "_no_muscle"})
            if (auto it = kv.find(p + "fit.hips_gap" + m); it != kv.end()) {
                const float v = strtof(it->second.c_str(), nullptr);
                out[std::string("fit.arm_gap") + m] = v == -16.f || v == -41.f ? kGapOff : kGapUsual;
            }
    return out;
}
ShapeFile compile(const Vals& v, int who) {
    ShapeFile s;
    if (v.empty()) return s;
    s.abs = baseVec(who);
    for (const Control& c : kControls) {
        const float x = valOf(v, std::string("body.") + c.key) / 100.f;
        if (x == 0) continue;
        s.abs[c.more] = clampCtl(baseOf(who, c.more) + (c.less ? std::max(x, 0.f) : x));
        if (c.less) s.abs[c.less] = clampCtl(baseOf(who, c.less) + std::max(-x, 0.f));
    }
    for (auto& a : s.abs) s.delta[a.first] = a.second - baseOf(who, a.first);
    s.shoulder = valOf(v, "fit.shoulder_w"), s.armsOut = valOf(v, "fit.arms_out");
    const float gap = valOf(v, "fit.arm_gap", kGapOff), gap0 = valOf(v, "fit.arm_gap_no_muscle", gap);
    s.hipsGap[1] = gap == kGapOff ? kNoGap : gap, s.hipsGap[0] = gap0 == kGapOff ? kNoGap : gap0;
    s.belly = BellyMove{valOf(v, "physics.belly"), valOf(v, "physics.belly_soft", 50.f), valOf(v, "physics.belly_rest", 50.f)};
    s.weight = valOf(v, "stats.weight");
    for (int i = 0; i < NF; ++i) s.face[i] = valOf(v, std::string("face.") + kFacePart[i]);
    s.ok = true;
    return s;
}

// ---- the body at Max, the stages below blended towards it ------------------------------------------------------------
// presets\<who>_14.ini is the user's, written when something is changed in the menu. As long as there is none, the mod's own goes:
// that of kShipped from defaults\ (or the file of 0.25 and before, which lay beside it). defaults\ is also what the editor can
// load: every .ini with rows of the character's; a name=.. row names it, else the file does.
struct Body { Vals v; ShapeFile s; };
Body g_body[2];
bool g_bodyDirty[2] = {};  // to be written
// The muscles at Max, beyond the game's: the same rows, but every one of them adds to what the body has without them (at the
// game's Muscle Max and whatever fat). presets\\<who>_muscle.ini is the user's, defaults\\muscle\\*.ini what can be loaded.
// The body at Min: the same rows, added to what the character has at the game's Low (whatever muscles). presets\\<who>_min.ini,
// defaults\\min\\*.ini. None: the game's Low.
enum Part14 { FAT = 0, MUSCLE = 1, LEAN = 2, SETS = 3 };
Body g_muscle[2], g_lean[2];
bool g_muscleDirty[2] = {}, g_leanDirty[2] = {};
const char* const kSetFile[SETS] = {"_14.ini", "_muscle.ini", "_min.ini"};
const char* const kSetDir[SETS] = {"defaults\\", "defaults\\muscle\\", "defaults\\min\\"};
const char* const kSetName[SETS] = {"body", "muscles", "body at Min"};
Body& bodyOf(int set, int who) { return set == MUSCLE ? g_muscle[who] : set == LEAN ? g_lean[who] : g_body[who]; }
bool& dirtyOf(int set, int who) { return set == MUSCLE ? g_muscleDirty[who] : set == LEAN ? g_leanDirty[who] : g_bodyDirty[who]; }
const std::pair<const char*, float> kMuscleStart[] = {{"body.upper_arm_muscle", 60.f}, {"body.triceps", 30.f}, {"body.forearm_muscle", 40.f}, {"body.shoulder_muscle", 30.f},
                                                      {"body.back_muscle", 30.f}, {"body.chest_muscle", 40.f}, {"body.neck_muscle", 10.f}, {"body.thigh_muscle", 40.f},
                                                      {"body.calf_muscle", 40.f}, {"body.butt_muscle", 20.f}};
struct Shipped { const char* file; const char* old; };
const Shipped kShipped[2] = {{"jason_default.ini", "jason_fat_max.ini"}, {"lucia_apple.ini", "lucia_fat_max.ini"}};
const char* const kShippedMuscle[2] = {"jason_buffed.ini", "lucia_the_juice.ini"};
const char* const kShippedLean[2] = {"jason_underweight.ini", "lucia_underweight.ini"};
const Vals kNothing = {{"body.chest_muscle", 0.f}};
void shapesChanged();  // (the clothes' part binds again, the pause menu's weights follow)
std::string bodyFile(int who, int set = 0) { return g_dir + "presets\\" + whoKey(who) + kSetFile[set]; }
bool fileVals(const std::string& path, int who, Vals& v, std::string* name = nullptr, bool muscle = false) {
    bool ok = false;
    const auto kv = readIni(path, &ok);
    v = readVals(kv, who, muscle);
    if (name && kv.count("name")) *name = kv.at("name");
    return ok && !v.empty();
}
Vals muscleStart(int who) {
    Vals v;
    for (const Control& c : kControls)
        for (const auto& r : kMuscleStart)
            if (std::string("body.") + c.key == r.first && hasControl(who, c)) v[r.first] = r.second;
    return v;
}
void loadShapes() {
    for (int w = 0; w < 2; ++w) {
        Vals v;
        const char* from = "own";
        if (!fileVals(bodyFile(w), w, v)) {
            from = "default";
            if (fileVals(g_dir + kShipped[w].old, w, v)) oldCap(v, w);
            else if (!fileVals(g_dir + "defaults\\" + kShipped[w].file, w, v)) logf("shape file missing: defaults\\%s", kShipped[w].file);
        }
        g_body[w].v = v, g_body[w].s = compile(v, w), g_bodyDirty[w] = false;
        const ShapeFile& s = g_body[w].s;
        if (s.ok)
            logf("%s's body at Max, %s: shoulder width %.2f cm, arms out %.1f deg, arm gap %.0f / %.0f, belly physics %.0f%%, weight %.0f lb", whoName(w), from, s.shoulder, s.armsOut,
                 s.hipsGap[0], s.hipsGap[1], s.belly.swing, s.weight);
        Vals m;
        const bool own = fileVals(bodyFile(w, MUSCLE), w, m, nullptr, true);
        const bool made = !own && fileVals(g_dir + "defaults\\muscle\\" + kShippedMuscle[w], w, m, nullptr, true);
        if (!own && !made) m = muscleStart(w);
        g_muscle[w].v = m, g_muscle[w].s = compile(m, w), g_muscleDirty[w] = false;
        logf("%s's muscles at Max: %s", whoName(w), own ? "own" : made ? kShippedMuscle[w] : "the start values");
        Vals l;
        const bool ownLow = fileVals(bodyFile(w, LEAN), w, l, nullptr, true);
        const bool madeLow = !ownLow && fileVals(g_dir + kSetDir[LEAN] + kShippedLean[w], w, l, nullptr, true);
        if (!ownLow && !madeLow) l = kNothing;
        g_lean[w].v = l, g_lean[w].s = compile(l, w), g_leanDirty[w] = false;
        logf("%s's body at Min: %s", whoName(w), ownLow ? "own" : madeLow ? kShippedLean[w] : "the game's Low");
    }
    shapesChanged();
}
std::string bodyText(int who, const Vals& v, int set = 0) {
    const bool mus = set == MUSCLE;
    std::string t = std::string(mus ? "# Heavy Weight: the added muscles of " : "# Heavy Weight: the body of ") + whoName(who) + (set == LEAN ? " at Min" : " at Max") + ". Written by " +
                    (mus ? "Edit Max Muscles" : set == LEAN ? "Edit Min Fat" : "Edit Max Fat") + " in the addon's menu.\r\n"
                    "# After a change by hand: Tools > Reload Settings Files.\r\n";
    auto row = [&](const std::string& key) {
        auto it = v.find(key);
        if (it == v.end()) return;
        char b[96];
        snprintf(b, sizeof b, "%s.%s=%g\r\n", whoKey(who), key.c_str(), double(it->second));
        t += b;
    };
    t += set == LEAN ? "# Body, percent, on top of the character's at the game's Low. Below 0: less.\r\n" : mus ? "# Body, percent, on top of the game's Muscle Max and the fat of the time.\r\n" : "# Body, percent, on top of the character's own.\r\n";
    for (const Control& c : kControls) row(std::string("body.") + c.key);
    t += "# Face fat, percent: cheeks, jaw (jowls), chin (double chin). 0 is none, up to 200.\r\n";
    for (const char* f : kFacePart) row(std::string("face.") + f);
    row("fit.shoulder_w");
    t += "# How much further than usual the arms hang away from the body, in degrees (0 to 30). It is a minimum: arms the game holds further out stay there. 0: as in the game.\r\n";
    row("fit.arms_out");
    t += "# Keeps the arms out of hips, butt and thighs: an arm that comes closer to the skin than this is pushed out softly. In centimetres,\r\n"
         "# -10 to 15. 0: they touch. Higher: more room between them. Below 0: the arm may sink in first. -11, or no row: nothing is pushed.\r\n"
         "# arm_gap: Muscle at Medium or higher. arm_gap_no_muscle: Muscle at Low.\r\n";
    row("fit.arm_gap"), row("fit.arm_gap_no_muscle");
    t += "# How the belly swings (percent), and the weight in the pause menu (pounds).\r\n";
    for (const char* k : {"physics.belly", "physics.belly_soft", "physics.belly_rest", "stats.weight"}) row(k);
    if (mus) t += "# How much of the body at Max fat the muscles at Max take away, percent: 0 none, 100 all of it.\r\n", row("mix.less_fat");
    if (mus) {
        t += "# The skin detail (normal map). Without fat our stages have the one of Enhanced; from the stage steroids_from on (5-11, 12: never) the one with steroids.\r\n"
             "# On top of fat: the game's own for Muscle Max, from the stage fat_from on (5-11, 12: never) the one of fat_map:\r\n"
             "# 0 Plain, 1 muscle Level 2, 2 Level 3, 3 Level 4, 4 Level 5 (Enhanced), 5 Level 5 with steroids.\r\n";
        row("skin.steroids_from"), row("skin.fat_map"), row("skin.fat_from");
        t += "# The second change on fat: always a stronger one than the first, and at a later stage.\r\n";
        row("skin.fat_map2"), row("skin.fat_from2");
    }
    return t;
}
void saveBody(int who, int set = 0) {
    CreateDirectoryA((g_dir + "presets").c_str(), nullptr);
    const std::string to = bodyFile(who, set), tmp = to + ".new";
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << bodyText(who, bodyOf(set, who).v, set);
    f.close();
    const bool ok = f.good() && MoveFileExA(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
    dirtyOf(set, who) = false;
    logf(ok ? "%s's %s saved" : "%s's %s could not be saved", whoName(who), kSetName[set]);
}
struct Default { std::string name; Vals v; };
std::vector<Default> listDefaults(int who, int set = 0) {
    std::vector<Default> out;
    const std::string at = g_dir + kSetDir[set];
    out.push_back({"Default Vanilla", kNothing});
    WIN32_FIND_DATAA fd{};
    const HANDLE h = FindFirstFileA((at + "*.ini").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        Default d;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !fileVals(at + fd.cFileName, who, d.v, &d.name, set != 0)) continue;
        if (std::none_of(d.v.begin(), d.v.end(), [](const auto& kv) { return kv.first.compare(0, 5, "body.") == 0; })) continue;  // another's, with a stray row of this one
        if (d.name.empty()) {  // lucia_very_round.ini -> Very Round
            std::string n = fd.cFileName;
            n = n.substr(0, n.rfind('.'));
            if (const std::string p = std::string(whoKey(who)) + "_"; n.compare(0, p.size(), p) == 0) n = n.substr(p.size());
            bool up = true;
            for (char& c : n) {
                if (c == '_') c = ' ';
                if (up) c = char(toupper(uint8_t(c)));
                up = c == ' ';
            }
            d.name = n;
        }
        if (d.name.size() > 60) d.name.resize(60);
        out.push_back(d);
    } while (out.size() < 60 && FindNextFileA(h, &fd));
    FindClose(h);
    return out;
}
// How far a stage is from the game's own Max (0) to the body at Max (1).
float partOf(int stage) { return stage >= kStages ? 0.f : std::min(1.f, std::max(0.f, float(stage - kVanillaMax) / float(kStages - 1 - kVanillaMax))); }

// The muscle stages: the game's four, then ours up to the muscles at Max. How far one of ours is towards them.
// Lucia has one more, stage 11, once the story has opened the game's fifth level to her: the muscles at Max are its.
constexpr int kMuscleStages = 11, kMuscleOwn = kMuscleStages - 4;
int topStage(int who) { return who == LUCIA ? kMuscleStages : kMuscleStages - 1; }
float musclePart(int who, int ours) { return std::min(1.f, std::max(0.f, float(ours - 4) / float(topStage(who) - 4))); }
// Lucia's level 5 is the game's own Enhanced body, and ours grow from there: how much of the muscles at Max, and of what Enhanced has over the
// game's Max, belongs to a part. Jason has no such body: his grow from the game's Max.
float addedPart(int who, float part) { return who == LUCIA ? std::max(0.f, (4 + part * float(topStage(who) - 4) - 5) / float(topStage(who) - 5)) : part; }
float enhancedPart(int who, float part) { return who == LUCIA ? std::min(std::max(0.f, part * float(topStage(who) - 4)), 1 - addedPart(who, part)) : 0.f; }
bool g_previewMuscle = false;
// What Preview Muscles shows: the game's four levels, Enhanced without and with steroids, then ours (stage 5 on).
constexpr int kPreviewMuscles = 6 + kMuscleOwn;
int g_previewMuscleAt = kPreviewMuscles - 1;
int previewOurs() { return g_previewMuscle && g_previewMuscleAt >= 6 ? g_previewMuscleAt - 1 : 0; }
int shownStage(int w);
int shownOurs(int w);  // the same for what is shown, so also all of them while they are edited  // 5..10, 0 none of ours
int shownLevel(int who);  // the game's muscle level shown instead of the real one: 0..3, 4 Enhanced, 5 with steroids; -1 none

// ---- the game's body kits: a kit brings the skin detail (normal maps) and the game's own body (controls) for a level ------------
enum Map { M_PLAIN, M_MEDIUM, M_HIGH, M_MAX, M_ENHANCED, M_STEROIDS, M_OTHER };
struct Kit { uint32_t kit, item; const char* name; int map; };
const std::vector<Kit> kKits[2] = {
    {{0xE9F2ED4Bu, 0x3D95302Fu, "Plain", M_PLAIN}, {0x6F683C05u, 0xBE8672B5u, "Fat Medium", M_OTHER}, {0xAC728273u, 0xAC77002Eu, "Fat High", M_OTHER},
     {0x53DEF458u, 0xD88FE72Du, "Fat Max", M_OTHER}, {0x4D10E1BFu, 0x154286CDu, "Muscle Level 2", M_MEDIUM}, {0x54241D4Cu, 0xBE097CA3u, "Fat High, with muscle", M_OTHER},
     {0xD689C14Fu, 0x8595C4C1u, "Muscle Level 3", M_HIGH}, {0x645A4C1Du, 0xD6304F1Eu, "Plain, with muscle", M_OTHER}, {0x89315C24u, 0x01B58F25u, "Muscle Level 4", M_MAX}},
    {{0x9A87447Au, 0x9D40F390u, "Plain", M_PLAIN}, {0x3B32B633u, 0x0493F95Du, "Plain (Fat Medium)", M_OTHER}, {0x6447F230u, 0x22A15897u, "Plain (Fat High)", M_OTHER},
     {0x7674BE54u, 0x29A6278Bu, "Fat Max", M_OTHER}, {0x47DEDC11u, 0xE3213548u, "Muscle Level 2", M_MEDIUM}, {0xA9948AE4u, 0xD3DD051Du, "Plain, with muscle", M_OTHER},
     {0x71DC640Du, 0x595DFCFCu, "Muscle Level 3", M_HIGH}, {0x7468DB97u, 0x7A9CF563u, "Muscle Level 3, with fat", M_OTHER}, {0x210D6637u, 0x4F23A9D1u, "Muscle Level 4", M_MAX},
     {0x14A7DFAEu, 0x4EEC8703u, "Muscle Level 5", M_ENHANCED}, {0x1DD9F212u, 0x60B2AA8Fu, "Muscle Level 5, Steroids", M_STEROIDS}}};
// The kit of each body id (muscle * 4 + fat; 16 Enhanced) in the game's fitness tables (1.0.2.1).
const uint32_t kRowKits[2][17] = {
    {0xE9F2ED4Bu, 0x6F683C05u, 0xAC728273u, 0x53DEF458u, 0x4D10E1BFu, 0x54241D4Cu, 0x54241D4Cu, 0x54241D4Cu, 0xD689C14Fu, 0x645A4C1Du, 0x54241D4Cu, 0x54241D4Cu, 0x89315C24u, 0x645A4C1Du,
     0x645A4C1Du, 0x645A4C1Du, 0},
    {0x9A87447Au, 0x3B32B633u, 0x6447F230u, 0x7674BE54u, 0x47DEDC11u, 0xA9948AE4u, 0xA9948AE4u, 0xA9948AE4u, 0x71DC640Du, 0x7468DB97u, 0xA9948AE4u, 0xA9948AE4u, 0x210D6637u, 0x7468DB97u,
     0x7468DB97u, 0x7468DB97u, 0x14A7DFAEu}};
const Kit* kitOf(int who, uint32_t kit) { for (const Kit& k : kKits[who]) if (k.kit == kit) return &k; return nullptr; }
const Kit* kitWorn(int who, uint32_t item) { for (const Kit& k : kKits[who]) if (k.item == item) return &k; return nullptr; }
uint32_t mapKit(int who, int map) {  // the plainest kit with that map; Jason has none above his Max
    if (who == JASON) map = std::min(map, int(M_MAX));
    for (const Kit& k : kKits[who]) if (k.map == map) return k.kit;
    return 0;
}
constexpr int kNever = 12;
// The skin rows, the second change on fat at least one step stronger and one stage later than the first (none left: never).
float skinVal(const Vals& v, const char* key) {
    if (!strcmp(key, "skin.steroids_from")) return valOf(v, key, 9.f);
    const float map = valOf(v, "skin.fat_map", float(M_MAX)), from = valOf(v, "skin.fat_from", 7.f);
    if (!strcmp(key, "skin.fat_map")) return map;
    if (!strcmp(key, "skin.fat_from")) return from;
    if (!strcmp(key, "skin.fat_map2")) return std::min(float(M_STEROIDS), std::max(map + 1, valOf(v, key, float(M_ENHANCED))));
    return map >= float(M_STEROIDS) ? float(kNever) : std::min(float(kNever), std::max(from + 1, valOf(v, key, 9.f)));
}
// Which kit a body shows. muscle: the game's level 0..4; ours: the added muscle stage 5..11, 0 none; stage: the fat stage.
uint32_t wantedKit(int who, int muscle, int ours, int stage) {
    if (stage < 0) return 0;
    const int fat = gameLevel(stage);  // all of our fat stages have the skin of the game's Max, those below Low of its Low
    if (ours <= 0) return muscle > 3 ? kRowKits[who][16] : kRowKits[who][muscle * 4 + fat];
    const Vals& v = g_muscle[who].v;
    if (fat == 0) return mapKit(who, float(ours) >= skinVal(v, "skin.steroids_from") ? M_STEROIDS : M_ENHANCED);
    if (float(ours) >= skinVal(v, "skin.fat_from2")) return mapKit(who, int(skinVal(v, "skin.fat_map2")));
    if (float(ours) >= skinVal(v, "skin.fat_from")) return mapKit(who, int(skinVal(v, "skin.fat_map")));
    return kRowKits[who][12 + fat];
}
#include "kit_bodies.inc"
// The body each kit brings. With it a skin goes on without its body.
std::map<uint32_t, Vec> g_kitBody[2];
struct Dress { int muscle = -1, fat = 0, ours = 0; } g_dress[2];  // the game's levels the body was last dressed for
const Vec* kitBody(int who, uint32_t kit) { auto it = g_kitBody[who].find(kit); return it != g_kitBody[who].end() ? &it->second : nullptr; }
bool kitsRead(int who) { return g_kitBody[who].size() == kKits[who].size(); }
void loadKits() {
    for (const KitRowJason& r : kKitBodyJason) for (size_t i = 0; i < kKits[JASON].size(); ++i) g_kitBody[JASON][kKits[JASON][i].kit][r.id] = r.v[i];
    for (const KitRowLucia& r : kKitBodyLucia) for (size_t i = 0; i < kKits[LUCIA].size(); ++i) g_kitBody[LUCIA][kKits[LUCIA][i].kit][r.id] = r.v[i];
}

// Per character state, kept in state.ini.
struct State {
    int vanilla = -1;   // the game's own fat level now: 0..3, -1 not known yet
    int extra = 0;      // stages above (or below) the vanilla level
    int muscle = 0;     // the game's muscle level: 0 Low .. 3 Max, as last read
    int health = 0;     // the most health she had before it was raised with stage 5; 0: not raised
    int mus = 0;        // muscle stages of ours on top of its Max: 1 is stage 5
    float full = 0;     // the belly after meals: 0 empty, 1 full (stuffTick)
    int phase = 0;      // Lucia's buffed phase (phaseTick): 1 seen, 2 unlocked by the mod, 3 its last mission seen
    Vec ref[4];         // the game's own fat controls at each vanilla level, as seen
};
State g_st[2];
bool g_enabled = true;
bool g_unlock = true;  // Unlock Weight Gain After Making Gainz
void storyForget();     // a load: what was seen of a story change is void
void calForget();
void stuffForget();
void phaseForget();
void liveInvalidate(double delay);  // the live fitness records are looked for again after this many seconds
bool g_preview = false;
int g_previewStage = 0;
bool g_dirty = false;
extern uintptr_t g_findHint;

void saveState() {
    std::ofstream f(g_dir + "state.ini", std::ios::trunc);
    if (!f) return;
    f << "# Heavy Weight state. vanilla: the game's fat level (0 Low .. 3 Max). extra: stages added on top.\n";
    char hint[40];
    snprintf(hint, sizeof hint, "find.hint=%llX\n", (unsigned long long)g_findHint);
    f << hint;
    for (int w = 0; w < 2; ++w) {
        const State& s = g_st[w];
        f << whoKey(w) << ".full=" << s.full << "\n";
        f << whoKey(w) << ".vanilla=" << s.vanilla << "\n" << whoKey(w) << ".extra=" << s.extra << "\n" << whoKey(w) << ".muscle=" << s.muscle << "\n" << whoKey(w) << ".mus=" << s.mus << "\n" << whoKey(w) << ".health=" << s.health << "\n" << whoKey(w) << ".phase=" << s.phase << "\n";
    }
    g_dirty = false;
}
// The game's own fat controls of both at each of its levels (1.0.2.1, read in game at Low muscle). Up to 0.22 they were
// learned on the way, and a muscular body was taken for the level's.
struct RefRow { uint32_t id; float at[2][4]; };  // Jason, Lucia: Low, Medium, High, Max
const RefRow kRefs[] = {
    {0x0978BF99u, {{0.0f, 0.0f, 0.0f, 0.44f}, {0.25f, 0.4f, 0.45f, 0.55f}}},
    {0x1D70BFC2u, {}},
    {0x334633C1u, {{0.0f, 0.0f, 0.0f, 0.31f}, {0.0f, 0.1f, 0.2f, 0.3f}}},
    {0x47164EB7u, {}},
    {0x49C5AC98u, {}},
    {0x4C92B04Au, {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.13f, 0.23f, 0.35f}}},
    {0x525A6395u, {{0.0f, 0.03f, 0.06f, 0.13f}, {0.3f, 0.36f, 0.45f, 0.55f}}},
    {0x596B89F1u, {}},
    {0x5A7029E5u, {{0.09f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}}},
    {0x6D8264CAu, {{0.0f, 0.0f, 0.0f, 0.4f}, {0.0f, 0.1f, 0.2f, 0.25f}}},
    {0x722B3991u, {{0.0f, 0.1f, 0.2f, 0.3f}, {0.0f, 0.13f, 0.15f, 0.25f}}},
    {0x74A5940Eu, {}},
    {0x7636CA63u, {{0.14f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}}},
    {0x7E5F130Bu, {{0.0f, 0.08f, 0.08f, 0.17f}, {0.0f, 0.1f, 0.2f, 0.25f}}},
    {0x9FFEC641u, {{0.24f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}}},
    {0xB0C81E7Fu, {{0.0f, 0.1f, 0.15f, 0.26f}, {0.0f, 0.13f, 0.2f, 0.3f}}},
    {0xB3925C52u, {}},
    {0xB65F7951u, {{0.0f, 0.1f, 0.2f, 0.3f}, {0.3f, 0.46f, 0.5f, 0.6f}}},
    {0xC8A41369u, {{0.0f, 0.2f, 0.5f, 0.7f}, {0.0f, 0.1f, 0.2f, 0.25f}}},
    {0xE79422CFu, {{0.26f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}}},
    {0xEFC4DBFFu, {}},
    {0xEFC858C0u, {{0.08f, 0.17f, 0.25f, 0.3f}, {0.1f, 0.2f, 0.3f, 0.4f}}},
    {0xFB039566u, {}},
    {0xFBC18785u, {{0.0f, 0.0f, 0.0f, 0.05f}, {0.0f, 0.06f, 0.12f, 0.24f}}},
};
void loadState() {
    auto kv = readIni(g_dir + "state.ini");
    if (kv.count("find.hint")) g_findHint = uintptr_t(strtoull(kv["find.hint"].c_str(), nullptr, 16));
    for (int w = 0; w < 2; ++w) {
        State& s = g_st[w];
        const std::string p = whoKey(w);
        if (kv.count(p + ".vanilla")) s.vanilla = std::max(-1, std::min(3, atoi(kv[p + ".vanilla"].c_str())));
        if (kv.count(p + ".extra")) s.extra = std::max(-kLows, std::min(kStages - 1, atoi(kv[p + ".extra"].c_str())));
        if (kv.count(p + ".muscle")) s.muscle = std::max(0, std::min(4, atoi(kv[p + ".muscle"].c_str())));
        if (kv.count(p + ".health")) s.health = std::max(0, std::min(100, atoi(kv[p + ".health"].c_str())));
        if (kv.count(p + ".phase")) s.phase = std::max(0, std::min(3, atoi(kv[p + ".phase"].c_str())));
        if (kv.count(p + ".full")) s.full = std::max(0.f, std::min(1.f, strtof(kv[p + ".full"].c_str(), nullptr)));
        if (kv.count(p + ".mus")) s.mus = std::max(0, std::min(topStage(w) - 4, atoi(kv[p + ".mus"].c_str())));
        for (int r = 0; r < 4; ++r)
            for (const RefRow& row : kRefs) s.ref[r][row.id] = row.at[w][r];
    }
}

int stageOf(int w) {
    const State& s = g_st[w];
    if (s.vanilla < 0) return -1;
    if (s.vanilla == 0 && s.extra < 0) return kStages - 1 + std::min(int(kLows), -s.extra);
    return std::max(0, std::min(kStages - 1, s.vanilla + s.extra));
}

// ============================================================================================
//  The game (build 1.0.2.1)
// ============================================================================================
constexpr uint32_t kGameBuild = 1794606036u, kImageSize = 0x0B06D000u;
constexpr uint32_t kEntityFromId = 0x04D9FA40, kSetParam = 0x04F95310, kResolveRva = 0x0526E340;
constexpr uint32_t kType3 = 0x0ABC3B18, kType1 = 0x099A9FE8, kType2 = 0x0A95DF30;
constexpr uint32_t kBodyDof = 0x2DEEFADD;
constexpr size_t kEcsOff = 0x9C;
constexpr uint32_t kJasonHash = 0x072B3FF4u, kLuciaHash = 0xD058819Fu;
const uint8_t kSigEntity[] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x17, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x09, 0x48, 0x8B};
const uint8_t kSigSet[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x58};
const uint8_t kSigResolve[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8};

uintptr_t g_base = 0;
int g_gameState = 0;  // 0 not checked, 1 ok, -1 not usable
bool g_fault = false;
std::string g_why;

// Keeps this module in memory for good: for when a thread or a hook can't be got out of it before an Insert reload.
bool g_detaching = false;  // inside DllMain: the module is going, whatever we do
void pinModule(const char* why) {
    if (g_detaching) return;
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&pinModule), &m);
    logf("unload: %s: this copy stays in memory", why);
}
// Threads inside one of our hooks (the unload waits for them).
struct InHook {
    volatile LONG& n;
    explicit InHook(volatile LONG& c) : n(c) { InterlockedIncrement(&n); }
    ~InHook() { InterlockedDecrement(&n); }
};
bool waitOut(volatile LONG& n) {
    for (int i = 0; i < 2000 && n > 0; ++i) Sleep(1);
    Sleep(20);  // the last instructions after the count
    return n <= 0;
}
bool peek(uintptr_t a, void* out, size_t n) {
    __try {
        memcpy(out, reinterpret_cast<const void*>(a), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
template <class T> bool rd(uintptr_t a, T& v) { return a > 0x10000 && peek(a, &v, sizeof(T)); }
bool sigOk(uint32_t rva, const uint8_t* b, size_t n) {
    uint8_t now[32] = {};
    return peek(g_base + rva, now, n) && memcmp(now, b, n) == 0;
}

bool gameOk() {
    if (g_gameState) return g_gameState > 0 && !g_fault;
    g_gameState = -1;
    g_base = reinterpret_cast<uintptr_t>(getGameBase());
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!g_base || !rd(g_base + 0x3C, pe) || pe < 0x40 || pe > 0x1000 || !rd(g_base + pe + 8, stamp) || !rd(g_base + pe + 0x18 + 0x38, size)) {
        g_why = "game image can't be read";
    } else if (stamp != kGameBuild || size != kImageSize) {
        g_why = "needs game build 1.0.2.1";
    } else if (!sigOk(kEntityFromId, kSigEntity, sizeof kSigEntity) || !sigOk(kSetParam, kSigSet, sizeof kSigSet) ||
               !sigOk(kResolveRva, kSigResolve, sizeof kSigResolve)) {
        g_why = "game routines not where 1.0.2.1 has them";
    } else {
        g_gameState = 1;
        logf("bound to game image %llX", (unsigned long long)g_base);
        return true;
    }
    logf("off: %s", g_why.c_str());
    return false;
}

uintptr_t guardedResolve(uint64_t a, uint64_t b) {
    alignas(16) uint64_t ref[2] = {a, b};
    __try {
        return reinterpret_cast<uintptr_t(__fastcall*)(const void*)>(g_base + kResolveRva)(ref);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fault = true;
        return 0;
    }
}
uintptr_t guardedEntity(uint32_t id) {
    __try {
        return reinterpret_cast<uintptr_t (*)(uint32_t)>(g_base + kEntityFromId)(id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fault = true;
        return 0;
    }
}
thread_local bool t_ours = false;  // inside one of our own setter calls (the setter log skips them)
void* g_setTarget = nullptr;        // what our calls go to: the setter, or its trampoline once it is hooked
bool guardedSetRaw(uintptr_t store, uint32_t id, float v) {
    __try {
        reinterpret_cast<void (*)(uintptr_t, uint32_t, float)>(g_setTarget ? g_setTarget : reinterpret_cast<void*>(g_base + kSetParam))(store, id, v);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fault = true;
        return false;
    }
}
bool guardedSet(uintptr_t store, uint32_t id, float v) {
    t_ours = true;
    const bool ok = guardedSetRaw(store, id, v);
    t_ours = false;
    return ok;
}
uintptr_t component(uintptr_t obj, size_t type) {
    for (int k = 0; k < 6; ++k) {
        uint8_t s = 0;
        if (!rd(obj + 0x18 + type * 6 + k, s)) return 0;
        if (s != 0x1E) {
            uintptr_t v = 0;
            return rd(obj + 0xA0 + size_t(s) * 8, v) ? v : 0;
        }
    }
    return 0;
}
uintptr_t storeOf(uintptr_t ped) {
    uint32_t ecs = 0;
    if (!ped || !rd(ped + kEcsOff, ecs) || !ecs) return 0;
    const uintptr_t ent = guardedEntity(ecs);
    uint8_t t3 = 0, t1 = 0, t2 = 0;
    if (!ent || !rd(g_base + kType3, t3) || !rd(g_base + kType1, t1) || !rd(g_base + kType2, t2)) return 0;
    const uintptr_t x = component(ent, t3);
    uintptr_t obj = 0, c = 0, s = 0;
    if (!x || !rd(x + 8, obj) || !obj) return 0;
    const uintptr_t a = component(obj, t1);
    uint8_t i = 0xFF;
    if (!a || !rd(a + 0x18, c) || !c || !rd(c + 0xC0 + t2, i) || i == 0xFF || !rd(c + 0x10 + size_t(i) * 8, s)) return 0;
    return s;
}
// Our body controls in the store, with their values now.
bool readDofs(uintptr_t s, Vec& out) {
    out.clear();
    uintptr_t list = 0, frame = 0;
    uint32_t n = 0;
    if (!s || !rd(s + 0x20, list) || !rd(s + 0x50, n) || n == 0 || n > 50000 || !rd(s + 0x68, frame) || !frame) return false;
    for (uint32_t k = 0; k < n; ++k) {
        uint32_t id = 0, ty = 0;
        uint16_t slot = 0;
        if (!rd(list + k * 12, id) || !rd(list + k * 12 + 4, ty) || !rd(list + k * 12 + 0xA, slot)) break;
        if (ty != kBodyDof || !isOurs(id)) continue;
        float v = 0;
        if (rd(frame + size_t(slot) * 4, v) && std::isfinite(v)) out[id] = v;
    }
    return !out.empty();
}

int whoOf(const Ped& p) {
    const uint32_t ch = uint32_t(PERSCHAR::VI_GET_PERSCHAR_CHARACTER_HASH(p));
    if (ch == kJasonHash) return JASON;
    if (ch == kLuciaHash) return LUCIA;
    for (int w : {JASON, LUCIA}) {
        const Entity pc = PERSCHAR::_CREATE_PERSISTENT_CHARACTER(w == JASON ? kJasonHash : kLuciaHash);
        if (pc.valid() && PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc) == p) return w;
    }
    return -1;
}


// ============================================================================================
//  What we hold on a ped (the played character, and any twin of it such as the wardrobe's)
// ============================================================================================
struct Hold {
    uintptr_t ped = 0;
    uintptr_t model = 0;        // its model's record (CPed +0x20)
    uintptr_t store = 0;        // its body store, as of the last tick
    Vec own;                    // the game's own value of each of our controls (what it last put there itself)
    Vec written;                // what we wrote and hold
    std::set<uint32_t> letGo;   // controls the game keeps setting: left to it
    std::map<uint32_t, std::pair<int, double>> fights;
};
Hold g_main;
std::vector<Hold> g_twins;
// The other one of the two, while in the world beside the played one (a companion, a cutscene): its peds, shaped by its
// own stage. g_model: each character's model record (one fixed place per model for the whole session).
std::vector<Hold> g_others;
uintptr_t g_model[2] = {};
std::vector<Hold> g_parked;  // what was held when the played character changed: the same peds get it back
int g_pedWho = -1;
double g_now = 0;
int g_shownStage[2] = {-2, -2};

Ped g_whoPed;
int g_whoCached = -1;
double g_whoAt = -10;
int playedWho(Ped& me) {
    me = PLAYER::PLAYER_PED_ID();
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me)) return -1;
    if (me == g_whoPed && g_now - g_whoAt < 2.0) return g_whoCached;
    const int w = whoOf(me);
    if (w != g_whoCached || me != g_whoPed) logf("played ped is %s", w < 0 ? "not Jason or Lucia" : whoName(w));
    g_whoPed = me, g_whoCached = w, g_whoAt = g_now;
    return w;
}

// The game's own values: what's in the store, unless it's what we wrote. True when the game wrote something.
bool syncOwn(Hold& h, const Vec& now) {
    bool gameWrote = false;
    for (auto& kv : now) {
        auto w = h.written.find(kv.first);
        if (w == h.written.end()) {
            auto o = h.own.find(kv.first);
            if (o == h.own.end() || std::fabs(o->second - kv.second) > 1e-5f) gameWrote = true;
            h.own[kv.first] = kv.second;
        } else if (std::fabs(w->second - kv.second) > 1e-4f) {
            h.own[kv.first] = kv.second;
            gameWrote = true;
            auto& f = h.fights[kv.first];
            if (g_now - f.second > 3.0) f = {0, g_now};
            if (++f.first > 45 && !h.letGo.count(kv.first)) {
                h.letGo.insert(kv.first);
                logf("control %08X keeps being set by the game: left to it", kv.first);
            }
        }
    }
    return gameWrote;
}
void restoreHold(Hold& h, uintptr_t store) {
    if (store)
        for (auto& w : h.written) {
            auto o = h.own.find(w.first);
            if (o != h.own.end()) guardedSet(store, w.first, o->second);
        }
    h.written.clear();
}
void applyHold(Hold& h, uintptr_t store, const Vec& now, const Vec& want) {
    for (auto it = h.written.begin(); it != h.written.end();) {
        if (want.count(it->first)) { ++it; continue; }
        auto o = h.own.find(it->first);
        if (o != h.own.end()) guardedSet(store, it->first, o->second);
        it = h.written.erase(it);
    }
    for (auto& w : want) {
        if (h.letGo.count(w.first)) continue;
        auto n = now.find(w.first);
        if (n != now.end() && std::fabs(n->second - w.second) <= 1e-4f) { h.written[w.first] = w.second; continue; }
        if (guardedSet(store, w.first, w.second)) h.written[w.first] = w.second;
    }
}

// The control values for a stage, over the game's own body (own). Empty: leave the game's body as it is.
// love: the share of love handles taken back while a garment asks for it (0..1), of what the stage added.
constexpr uint32_t kLoveHandles = 0xB0C81E7Fu;
int dressedMuscle(int who) {
    if (const int l = shownLevel(who); l >= 0) return std::min(l, 4);
    return g_dress[who].muscle >= 0 ? g_dress[who].muscle : g_st[who].muscle;
}
const Vec* levelBody(int who, int muscle, int fat) { return kitsRead(who) ? kitBody(who, kRowKits[who][muscle * 4 + fat]) : nullptr; }
// share: how much of the body at Max is left beside the muscles (1: all).
Vec fatTargets(int who, int stage, const Vec& own, float love, float share = 1) {
    Vec out;
    const State& s = g_st[who];
    if (stage < 0) return out;
    if (stage <= kVanillaMax) {
        if (stage == s.vanilla) return out;  // the game's own body is that stage
        if (const Vec* b = levelBody(who, std::min(3, dressedMuscle(who)), stage)) {  // known whole, with that level's muscles
            for (auto& kv : *b)
                if (auto o = own.find(kv.first); o != own.end() && std::fabs(o->second - kv.second) > 1e-4f) out[kv.first] = kv.second;
            return out;
        }
        for (auto& kv : s.ref[stage])
            if (own.count(kv.first)) out[kv.first] = kv.second;
        return out;
    }
    // Where the extended stages start: the vanilla Max body (fat controls as learned; the rest as the game has them now).
    Vec start = own;
    // With muscles the game's Max is a leaner body, so it is that of her muscle level when the kits are known.
    const Vec* const max = levelBody(who, std::min(3, dressedMuscle(who)), kVanillaMax);
    for (auto& kv : max ? *max : s.ref[kVanillaMax])
        if (start.count(kv.first)) start[kv.first] = kv.second;
    // Our muscle levels shown on a lower one of the game's (a preview, the editor): fat and shapes as at the game's Max, the muscles are taken there after this.
    if (const Vec* const top = max && dressedMuscle(who) < 3 && shownOurs(who) > 0 ? levelBody(who, 3, kVanillaMax) : nullptr)
        for (auto& kv : *top)
            if (start.count(kv.first) && kindOf(kv.first) != K_MUSCLE) start[kv.first] = kv.second;

    // The body at Max: absolute values for fat and shape controls, deltas on the game's own for muscle.
    const ShapeFile& to = g_body[who].s;
    if (!to.ok) return out;
    const float t = partOf(stage) * share;
    for (auto& kv : own) {
        const uint32_t id = kv.first;
        auto g = [&](const Vec& v, float def) { auto it = v.find(id); return it != v.end() ? it->second : def; };
        float v;
        if (kindOf(id) == K_MUSCLE) {
            const float d = g(to.delta, 0) * t;
            if (d == 0 && !max) continue;
            v = start[id] + d;
        } else {
            const float s0 = g(start, kv.second);
            v = lerp(s0, g(to.abs, s0), t);
            if (id == kLoveHandles && love > 0 && v > s0) v = lerp(clampCtl(v), s0, std::min(1.f, love));
        }
        v = clampCtl(v);
        if (std::fabs(v - kv.second) > 1e-4f) out[id] = v;
    }
    return out;
}

// The game's own muscles at its Max (1.0.2.1, Lucia, read in game right after Enhanced ended). Our stages go on from there, so when
// her body is at another level (a preview) it is first taken there. Jason's aren't known: his go on from what he has.
const BaseRow kMuscleMax[] = {{0x083E8443u, 1.f}, {0x2267FEEBu, 0.6f}, {0x33C4E1EAu, 0.3f}, {0x37657A6Bu, 0.2f}, {0x3F088CD7u, 1.f}, {0x798AA11Fu, 0.75f}, {0x860A629Au, 1.f},
                              {0x97D111CFu, 0.5f}, {0x9E37DC2Eu, 0.7f}, {0xA981E727u, 0.7f}, {0xAB82DA7Bu, 0.4f}, {0xF8CA1901u, 0.25f}, {0xFC1AAED3u, 0.f}};
const BaseRow kNotEnhanced[] = {{0x5A7029E5u, 0.f}, {0x48F90678u, 0.15f}};  // what Enhanced changes besides: leaner arms, smaller breasts
float fatShare(int who, float m) { return 1.f - std::min(1.f, std::max(0.f, valOf(g_muscle[who].v, "mix.less_fat") * 0.01f * addedPart(who, m))); }
// Below the game's Low: a share of the body at Min on top of out, the targets at Low. share: what the muscles leave of it (Replace Fat).
Vec lowTargets(int who, int stage, const Vec& own, Vec out, float share = 1) {
    const float t = lowPart(stage) * share;
    if (t <= 0) return out;
    auto at = [&](uint32_t id) { auto o = out.find(id); return o != out.end() ? o->second : own.at(id); };
    auto put = [&](uint32_t id, float v) {
        v = clampCtl(v);
        if (std::fabs(v - own.at(id)) > 1e-4f) out[id] = v;
        else out.erase(id);
    };
    for (const Control& c : kControls) {
        const float x = valOf(g_lean[who].v, std::string("body.") + c.key) * 0.01f * t;
        if (x == 0 || !own.count(c.more)) continue;
        if (c.less && own.count(c.less)) {  // each way: first what there is of the other
            const uint32_t to = x > 0 ? c.more : c.less, from = x > 0 ? c.less : c.more;
            const float take = std::min(std::fabs(x), std::max(0.f, at(from)));
            put(from, at(from) - take), put(to, at(to) + std::fabs(x) - take);
        } else {
            put(c.more, at(c.more) + x);
        }
    }
    return out;
}
// The control values for a fat stage and m of the added muscles (0..1) over the game's own body. Empty: the game's body as it is.
Vec shapeTargets(int who, int stage, const Vec& own, float love = 0, float m = 0) {
    if (stage >= kStages) return lowTargets(who, stage, own, shapeTargets(who, 0, own, love, m), fatShare(who, m));
    Vec out = fatTargets(who, stage, own, love, fatShare(who, m));
    const ShapeFile& to = g_muscle[who].s;
    if (stage < 0 || m <= 0 || !to.ok) return out;
    auto at = [&](uint32_t id) { auto o = out.find(id); return o != out.end() ? o->second : own.at(id); };
    auto put = [&](uint32_t id, float v) {
        v = clampCtl(v);
        if (std::fabs(v - own.at(id)) > 1e-4f) out[id] = v;
        else out.erase(id);
    };
    const int level = dressedMuscle(who), fat = std::min(stage, int(kVanillaMax));
    const Vec* max = level != 3 ? levelBody(who, 3, fat) : nullptr;
    if (max) {  // from the level she has to the game's Max at that fat
        const Vec* from = levelBody(who, std::min(3, level), kVanillaMax);
        for (auto& b : *max) {
            if (!own.count(b.first)) continue;
            const int kind = kindOf(b.first);
            // on a fat stage of ours the fat and the shapes come from the body at Max, whatever the muscle level
            const float is = stage <= kVanillaMax ? at(b.first) : kind == K_FAT || kind == K_SHAPE || !from || !from->count(b.first) ? b.second : from->at(b.first);
            put(b.first, at(b.first) + b.second - is);
        }
    }
    const float more = enhancedPart(who, m), added = addedPart(who, m);
    if (const Vec *high = kitBody(who, mapKit(who, skinVal(g_muscle[who].v, "skin.steroids_from") <= 5 ? M_STEROIDS : M_ENHANCED)), *low = levelBody(who, 3, 0); more > 0 && high && low)
        for (auto& b : *high)
            if (auto l = low->find(b.first); own.count(b.first) && l != low->end() && b.second != l->second) put(b.first, at(b.first) + (b.second - l->second) * more);
    if (!max && who == LUCIA && level != 3)
        for (const BaseRow& b : kMuscleMax)
            if (own.count(b.id)) put(b.id, at(b.id) + (b.v - own.at(b.id)) * m);
    if (!max && who == LUCIA && level > 3)
        for (const BaseRow& b : kNotEnhanced)
            if (own.count(b.id)) put(b.id, at(b.id) + (b.v - own.at(b.id)) * m);
    for (const Control& c : kControls) {
        float x = valOf(g_muscle[who].v, std::string("body.") + c.key) * 0.01f * added;
        if (x == 0 || !own.count(c.more)) continue;
        if (c.less && x < 0 && own.count(c.less)) {  // less of it: first what there is too much of, then the other way
            const float take = std::min(-x, std::max(0.f, at(c.more)));
            put(c.more, at(c.more) - take), put(c.less, at(c.less) - x - take);
        } else {
            put(c.more, at(c.more) + x);
        }
    }
    return out;
}

namespace cfit {
struct WornItem { uint32_t item, cat; };
std::vector<WornItem> wornBy(uintptr_t ped);
}
constexpr uint32_t kBodyKit = 0x1E047664u;  // the category of the body kits' items
extern double g_now;
// The kit a ped wears, looked at a few times a second; young: it changed a moment ago.
const Kit* g_kitTest = nullptr;  // the offline tests' answer
const Kit* wornKit(int who, uintptr_t ped, bool* young = nullptr, double* since = nullptr) {
    if (g_kitTest) { if (young) *young = false; if (since) *since = -100; return g_kitTest; }
    struct Seen { uint32_t item = 0; double at = -10, since = -10; };
    static std::map<uintptr_t, Seen> seen;
    if (seen.size() > 64) seen.clear();
    Seen& s = seen[ped];
    if (g_now - s.at > 0.2 || g_now < s.at) {
        s.at = g_now;
        for (const auto& w : cfit::wornBy(ped))
            if (w.cat == kBodyKit && w.item != s.item) s.item = w.item, s.since = g_now;
    }
    if (young) *young = g_now - s.since < 2.0;
    if (since) *since = s.since;
    return kitWorn(who, s.item);
}
bool g_muscleKnown[2] = {true, true};  // false after a load until the record is found, when the save's muscle level wasn't kept
double g_freshUntil = -1;              // the world was just loaded
// After a load a ped can have the values of the save before on it (put there while the ticks stood still). They aren't the game's own:
// those are the worn kit's. What is there counts as written by us, so it is taken back.
void freshFrom(Hold& h, int who, const Kit* k, const Vec& now) {
    if (!kitsRead(who) || !k) return;
    for (auto& c : *kitBody(who, k->kit)) {
        auto n = now.find(c.first);
        if (n == now.end()) continue;
        h.own[c.first] = c.second;
        if (std::fabs(n->second - c.second) > 1e-4f) h.written[c.first] = n->second;
    }
}
// The same after a change of kits: some name fewer controls than others, and the game leaves what the kit before had there (Jason's fat Max
// puts fat on his arms and neck, his bodies with muscle don't take it off).
void freshOwn(Hold& h, int who, const Vec& now) {
    double since = -10;
    const Kit* const k = wornKit(who, h.ped, nullptr, &since);
    if (g_now < g_freshUntil || g_now - since < 5.0) freshFrom(h, who, k, now);
}
// The game's own body for the levels she was dressed for, when the kit she wears is another one's (only its skin is wanted). own: as it is.
bool bodyBase(int who, const Kit* worn, bool young, Vec& own) {
    Dress d = g_dress[who];
    if (d.muscle < 0 && g_muscleKnown[who] && g_st[who].vanilla >= 0) d.muscle = g_st[who].muscle, d.fat = d.muscle > 3 ? 0 : g_st[who].vanilla;  // (the record isn't found yet)
    if (!worn || d.muscle < 0 || !kitsRead(who)) return false;
    const uint32_t kit = d.muscle > 3 ? (worn->map == M_STEROIDS ? worn->kit : kRowKits[who][16]) : kRowKits[who][d.muscle * 4 + d.fat];
    const Vec* b = kitBody(who, kit);
    if (!b || (worn->kit == kit && !young)) return false;
    for (auto& c : *b) if (auto o = own.find(c.first); o != own.end()) o->second = c.second;
    return true;
}
// ---- the stuffed belly's shape ----
// A few controls of the belly on top of whatever body there is, by how full it is. The game moves the clothes along with these (pushing
// the belly's bones instead, as tried in 0.28, left the clothes behind). Per character in stuffed.ini: "lucia.body.belly_round=40".
constexpr const char* kStuffKeys[] = {"body.belly_fat", "body.belly_round", "body.love_handles"};
constexpr int kStuffN = int(sizeof kStuffKeys / sizeof *kStuffKeys);
const float kStuffShipped[2][kStuffN] = {{50, 20, 0}, {50, 15, 10}};  // Jason, Lucia
Vals g_stuff[2];
bool g_stuffOn = true;
float g_stuffShown[2] = {-1, -1};  // what is on the body: follows State::full smoothly, or 1 while its page is open; below 0: not begun
bool g_stuffQuick[2] = {};         // on its way to or from what the page shows: faster
int g_stuffEdit = -1;              // whose belly is shown full while its page is open
bool isStuff(uint32_t id) { return id == 0xEFC858C0u || id == 0x74A5940Eu || id == 0xA1AEDE2Au || id == 0xB0C81E7Fu || id == 0x9FFEC641u; }
float stuffShown(int who) {
    if (who < 0 || who > 1) return 0;
    return g_stuffShown[who] >= 0 ? g_stuffShown[who] : g_stuffOn ? g_st[who].full : 0.f;
}
void addStuffed(int who, const Vec& own, Vec& out) {
    const float full = stuffShown(who);
    if (full <= 0) return;
    auto at = [&](uint32_t id) { auto i = out.find(id); return i != out.end() ? i->second : own.at(id); };
    for (const Control& c : kControls) {
        float x = valOf(g_stuff[who], std::string("body.") + c.key) * 0.01f;
        if (x == 0 || !own.count(c.more)) continue;
        if (c.less && x > 0 && own.count(c.less)) x += std::max(0.f, at(c.less));  // a thin body's belly is drawn in: none of that is left when it is full
        x *= full;
        if (c.less && own.count(c.less)) {  // first what there is too much of the other way
            const uint32_t to = x > 0 ? c.more : c.less, from = x > 0 ? c.less : c.more;
            const float take = std::min(std::fabs(x), std::max(0.f, at(from)));
            if (take > 0) out[from] = clampCtl(at(from) - take);
            out[to] = clampCtl(at(to) + std::fabs(x) - take);
        } else {
            out[c.more] = clampCtl(at(c.more) + x);
        }
    }
}
Vec bodyTargets(int who, int stage, const Vec& own, float love, float m, uintptr_t ped);
// The control values a ped gets over what the game has on it (own).
Vec targets(int who, int stage, const Vec& own, float love = 0, float m = 0, uintptr_t ped = 0) {
    if (stage < 0) return {};
    Vec out = bodyTargets(who, stage, own, love, m, ped);
    addStuffed(who, own, out);
    return out;
}
Vec bodyTargets(int who, int stage, const Vec& own, float love, float m, uintptr_t ped) {
    if (stage < 0) return {};
    Vec base = own;
    bool young = false;
    const Kit* const worn = ped ? wornKit(who, ped, &young) : nullptr;
    const int level = ped && who == g_pedWho ? shownLevel(who) : -1;
    if (level >= 0) {  // a level of the game's shown: its body, whatever is worn
        const Vec* b = kitBody(who, level > 3 ? mapKit(who, level > 4 ? M_STEROIDS : M_ENHANCED) : kRowKits[who][level * 4 + std::max(0, std::min(int(kVanillaMax), g_st[who].vanilla))]);
        for (auto& o : base)
            if (auto v = b->find(o.first); v != b->end()) o.second = v->second;
    } else if (!bodyBase(who, worn, young, base) && !(m > 0 && dressedMuscle(who) > 3)) {
        return shapeTargets(who, stage, own, love, m);
    }
    Vec shape = level > 3 ? lowTargets(who, stage, base, Vec{}) : shapeTargets(who, stage, base, love, m);
    if (level < 0 && m > 0 && dressedMuscle(who) > 3)  // Enhanced in the story: never less muscle than the game gives her there
        for (auto it = shape.begin(); it != shape.end();)
            if (kindOf(it->first) == K_MUSCLE && it->second < base[it->first]) it = shape.erase(it);
            else ++it;
    Vec out;
    for (auto& o : own) {
        auto t = shape.find(o.first);
        const float v = t != shape.end() ? t->second : base[o.first];
        if (std::fabs(v - o.second) > 1e-4f) out[o.first] = v;
    }
    return out;
}

// The stage a character shows: Preview is for the played one only.
// While the body at Max is open in the editor, that one; with the muscles open, all of those on the fat it has.
struct Edit { bool on = false; int who = -1, set = 0; double beat = -10; Vals was; } g_edit;
int shownStage(int w);
float shownAdded(int w);
float shownMuscle(int w) {
    return w < 0 ? 0.f : musclePart(w, shownOurs(w));
}
float shownAdded(int w) { return w < 0 ? 0.f : addedPart(w, shownMuscle(w)); }  // (none at level 5)
constexpr bool g_muscleOn = true;  // muscle levels: always on (the menu's toggle is gone)
// The stage the body was last dressed for, as the game's own levels show only then.
int realOurs(int w) {
    const Dress& d = g_dress[w];
    const int mus = d.muscle >= 0 ? d.ours : g_st[w].mus, level = d.muscle >= 0 ? d.muscle : g_st[w].muscle;
    return g_muscleOn && mus > 0 && level >= 3 ? mus + 4 : 0;
}
int shownOurs(int w) {
    if (w == g_pedWho && g_edit.on && g_edit.who == w && g_edit.set == MUSCLE) return topStage(w);
    if (w == g_pedWho && g_previewMuscle) return std::min(topStage(w), previewOurs());
    return realOurs(w);
}
int shownLevel(int w) {
    if (!g_previewMuscle || previewOurs() || w != g_pedWho || w < 0 || !kitsRead(w) || (g_edit.on && g_edit.who == w && g_edit.set == MUSCLE)) return -1;
    return g_previewMuscleAt > 3 && (w == JASON || gameLevel(shownStage(w)) > 0) ? 3 : g_previewMuscleAt;  // (the game has no Enhanced with fat)
}
int shownStage(int w) {
    if (g_edit.on && w == g_edit.who && w == g_pedWho && g_edit.set != MUSCLE) return g_edit.set == LEAN ? kLowest : kStages - 1;
    return g_preview && w == g_pedWho ? g_previewStage : stageOf(w);
}

// A ped seen for the first time (now: its controls) can have our values on it already: it was held before the played
// character changed, or by this mod before an Insert reload. They must not pass for the game's own: muscle deltas would be
// added twice and the vanilla body learned wrong. Taken from what was held, else told by the stage's fat and shape values.
bool adopt(Hold& h, int who, const Vec& now) {
    for (auto it = g_parked.begin(); it != g_parked.end(); ++it)
        if (it->ped == h.ped && it->model == h.model && it->store == h.store) {
            h = *it;
            g_parked.erase(it);
            return !h.written.empty();
        }
    if (const Kit* k = wornKit(who, h.ped); k && kitsRead(who)) {
        // Told by the body the worn kit brings: with ours on top of it, it would be what is there now.
        Vec own = now;
        for (auto& c : *kitBody(who, k->kit)) if (auto o = own.find(c.first); o != own.end()) o->second = c.second;
        const Vec want = targets(who, stageOf(who), own, 0, musclePart(who, realOurs(who)), h.ped);
        int off = 0;
        for (auto& kv : want) off += kv.first != kLoveHandles && !isStuff(kv.first) && std::fabs(now.at(kv.first) - kv.second) > 2e-3f;
        if ((want.size() >= 5 && off <= 2) || (stageOf(who) >= kStages && !want.empty() && off == 0)) {
            for (auto& kv : want) h.written[kv.first] = now.at(kv.first);
            h.own = own;
            return true;
        }
    }
    const int stage = stageOf(who);
    if (!overMax(stage) || g_st[who].ref[g_st[who].vanilla].empty()) return false;
    Vec own = now;
    const Vec* const level = levelBody(who, std::min(3, dressedMuscle(who)), g_st[who].vanilla);
    for (auto& kv : level ? *level : g_st[who].ref[g_st[who].vanilla])
        if (own.count(kv.first) && kindOf(kv.first) == K_FAT) own[kv.first] = kv.second;
    const ShapeFile& to = g_body[who].s;
    if (!to.ok) return false;
    for (auto& kv : to.abs)
        if (kindOf(kv.first) == K_SHAPE && own.count(kv.first)) own[kv.first] = kv.second - to.delta.at(kv.first);
    const Vec want = targets(who, stage, own);
    int same = 0;
    for (auto& kv : want) {
        if (kindOf(kv.first) == K_MUSCLE || kv.first == kLoveHandles || isStuff(kv.first)) continue;  // (love handles: less under some clothes)
        if (std::fabs(now.at(kv.first) - kv.second) > 1e-3f) return false;
        ++same;
    }
    if (same < 5) return false;
    for (auto& kv : want) {
        if (kindOf(kv.first) == K_MUSCLE) own[kv.first] = clampCtl(2 * now.at(kv.first) - kv.second);  // want = now + delta here
        h.written[kv.first] = now.at(kv.first);
    }
    h.own = own;
    return true;
}

bool recPut(uintptr_t a, uint32_t v);
// What the game's record says the level is, counting a step that waits in it by day: the game itself works its step out in the
// night, so such a one is this mod's, from a save made with 0.14 to 0.22 (they had her dressed anew that way).
int levelOf(const uint32_t* f) {
    if (int32_t(f[3]) == 1 && f[2] < 3) return int(f[2]) + 1;
    if (int32_t(f[3]) == -1 && f[2] == 1) return 0;
    return int(f[2]);
}

// The vanilla level from the game's own fat controls.
bool g_attrHooked = false;
void classify(int who) {
    State& s = g_st[who];
    if (s.vanilla < 0 || g_attrHooked) return;  // (the level comes from the game's report)
    const Vec fat = fatOnly(g_main.own);
    if (fat.empty()) return;
    const float fi = fatIndex(fat);
    int best = -1;
    float bd = 0.02f;
    for (int r = 0; r < 4; ++r)
        if (const float d = std::fabs(fi - fatIndex(s.ref[r])); d <= bd) bd = d, best = r;
    if (best < 0 || best == s.vanilla) return;
    logf("%s: the body is vanilla %s now (was %s)", whoName(who), kVanillaName[best], kVanillaName[s.vanilla]);
    s.vanilla = best;
    g_dirty = true;
}

// ============================================================================================
//  Saves: which slot the game loads and writes (seen from the layer opening the save files)
// ============================================================================================
// Under larp / Vodka a save slot is a folder ...\saves\...\SARC000N~<hash>\v<version>\ with blob "0" (the save) and
// "1" (its header, read for the load menu). Reading blob 0 is a load; creating a file in the folder is a save. Opened without
// the right to read it, blob 0 is only looked up for its size: Vodka does that to every slot whenever the saves are listed.
// vodka.exe opens them with kernel32 CreateFileW, so its import of it is pointed here.
using CreateFileWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateFileWFn g_realCreateFileW = nullptr;
std::vector<void**> g_patched;
volatile LONG g_inHook = 0;
CRITICAL_SECTION g_evLock;
bool g_evLockInit = false;
struct SaveEvent { bool load; int slot; ULONGLONG t; };  // t: the real time, as the ticks stop in the pause menu
std::vector<SaveEvent> g_events;

// The ticks stop in the pause menu, so a save made there and the game quit from the same menu was never heard of: its slot
// kept the stages of the save before it. So the hook itself adds the slot's rows to saves.ini (the last row of a slot
// counts), from what the last tick left here. The next tick, if one comes, writes the whole file anyway. Under g_evLock.
struct LastStages { bool ok = false; std::string file; int v[2][6] = {}; } g_last;
int g_hookSlot = -1;
ULONGLONG g_hookSlotT = 0;
void addSlotRows(int slot) {
    if (!g_last.ok) return;
    const ULONGLONG t = GetTickCount64();
    if (slot == g_hookSlot && t - g_hookSlotT < 2000) return;  // the other files of the same save
    // one other slot was read since the last tick: likely a load, and then these aren't the stages of this save
    std::set<int> read;
    for (const SaveEvent& e : g_events)
        if (e.load && e.slot != slot) read.insert(e.slot);
    if (read.size() == 1) return;
    std::ofstream f(g_last.file, std::ios::app);
    for (int w = 0; w < 2; ++w) {
        const int* v = g_last.v[w];
        f << slot << "." << whoKey(w) << "=" << v[0] << "," << v[1] << "," << v[2] << "," << v[3];
        if (v[4] || v[5]) f << "," << v[4];
        if (v[5]) f << "," << v[5];
        f << "\n";
    }
    g_hookSlot = slot, g_hookSlotT = t;
}

int slotOf(const wchar_t* path) {
    const wchar_t* s = wcsstr(path, L"\\saves\\");
    if (!s) s = wcsstr(path, L"/saves/");
    if (!s) return -1;
    const wchar_t* c = wcsstr(s, L"SARC");
    if (!c) return -1;
    int n = 0;
    for (int i = 4; i < 8; ++i) {
        if (c[i] < L'0' || c[i] > L'9') return -1;
        n = n * 10 + (c[i] - L'0');
    }
    return n;
}
void noteFile(const wchar_t* path, DWORD access, DWORD disp) {
    const int slot = slotOf(path);
    if (slot < 0) return;
    const wchar_t* leaf = wcsrchr(path, L'\\');
    const wchar_t* leaf2 = wcsrchr(path, L'/');
    if (leaf2 > leaf) leaf = leaf2;
    leaf = leaf ? leaf + 1 : path;
    const bool writing = (access & GENERIC_WRITE) || disp == CREATE_ALWAYS || disp == CREATE_NEW;
    const bool reading = (access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA)) != 0;
    const bool load = !writing && reading && wcscmp(leaf, L"0") == 0;
    if (!writing && !load) return;
    EnterCriticalSection(&g_evLock);
    if (g_events.size() >= 64) g_events.erase(g_events.begin());  // (the last ones count)
    g_events.push_back({load, slot, GetTickCount64()});
    if (writing) addSlotRows(slot);
    LeaveCriticalSection(&g_evLock);
}
HANDLE WINAPI hookCreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl) {
    InterlockedIncrement(&g_inHook);
    HANDLE h = g_realCreateFileW(name, access, share, sa, disp, flags, tmpl);
    if (name && h != INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        noteFile(name, access, disp);
        SetLastError(err);
    }
    InterlockedDecrement(&g_inHook);
    return h;
}
bool hookSaves() {
    if (!g_patched.empty()) return true;  // since the module was loaded
    if (!g_evLockInit) InitializeCriticalSection(&g_evLock), g_evLockInit = true;
    const HMODULE exe = GetModuleHandleW(nullptr);
    void* k32 = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateFileW"));
    HMODULE kbm = GetModuleHandleW(L"kernelbase.dll");
    void* kb = kbm ? reinterpret_cast<void*>(GetProcAddress(kbm, "CreateFileW")) : nullptr;
    if (!exe || !k32) return false;
    auto* b = reinterpret_cast<uint8_t*>(exe);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(b);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); d->Name; ++d)
        for (auto* t = reinterpret_cast<void**>(b + d->FirstThunk); *t; ++t) {
            if (*t != k32 && (!kb || *t != kb)) continue;
            if (!g_realCreateFileW) g_realCreateFileW = reinterpret_cast<CreateFileWFn>(*t);
            DWORD old = 0;
            if (!VirtualProtect(t, sizeof(void*), PAGE_READWRITE, &old)) continue;
            *t = reinterpret_cast<void*>(&hookCreateFileW);
            VirtualProtect(t, sizeof(void*), old, &old);
            g_patched.push_back(t);
        }
    return !g_patched.empty();
}
void unhookSaves() {
    for (void** t : g_patched) {
        DWORD old = 0;
        if (VirtualProtect(t, sizeof(void*), PAGE_READWRITE, &old)) {
            *t = reinterpret_cast<void*>(g_realCreateFileW);
            VirtualProtect(t, sizeof(void*), old, &old);
        }
    }
    g_patched.clear();
    if (!waitOut(g_inHook)) pinModule("a file call is still inside the save hook");
}

// Each slot's stages: saves.ini, "<slot>.<who>=<vanilla>,<extra>,<mus>,<the game's muscle level>", then State::phase and how full the belly is (of 1000) if there are any.
struct SlotStages { int vanilla, extra, mus, muscle = -1, phase = 0, full = 0; };
int fullOf(int w) { return int(std::lround(g_st[w].full * 1000)); }
std::map<int, SlotStages> g_slot[2];
int g_loadedSlot = -1;
void loadSlots() {
    auto kv = readIni(g_dir + "saves.ini");
    for (auto& e : kv) {
        int slot = -1;
        char who[16] = "";
        if (sscanf(e.first.c_str(), "%d.%15s", &slot, who) != 2 || slot < 0) continue;
        int v = -1, x = 0, m = 0, g = -1, ph = 0, fu = 0;
        if (sscanf(e.second.c_str(), "%d,%d,%d,%d,%d,%d", &v, &x, &m, &g, &ph, &fu) < 2) continue;
        const int w = strcmp(who, "jason") == 0 ? JASON : strcmp(who, "lucia") == 0 ? LUCIA : -1;
        if (w >= 0) g_slot[w][slot] = {v, x, std::max(0, std::min(topStage(w) - 4, m)), g >= 0 && g <= 4 ? g : -1, std::max(0, std::min(3, ph)), std::max(0, std::min(1000, fu))};
    }
}
void saveSlots() {
    struct Lock {  // (the save hook adds to the file from the layer's thread)
        const bool on = g_evLockInit;
        Lock() { if (on) EnterCriticalSection(&g_evLock); }
        ~Lock() { if (on) LeaveCriticalSection(&g_evLock); }
    } lock;
    std::ofstream f(g_dir + "saves.ini", std::ios::trunc);
    f << "# Heavy Weight per save slot (SARC number): <slot>.<who>=<vanilla fat level>,<added fat stages>,<added muscle stages>,<vanilla muscle level>\n";
    for (int w = 0; w < 2; ++w)
        for (auto& s : g_slot[w]) f << s.first << "." << whoKey(w) << "=" << s.second.vanilla << "," << s.second.extra << "," << s.second.mus << "," << s.second.muscle << (s.second.phase || s.second.full ? "," + std::to_string(s.second.phase) : "") << (s.second.full ? "," + std::to_string(s.second.full) : "") << "\n";
}
// A load is told apart from the load menu: the menu may read every slot's save at once, a load reads one slot's, and only
// a load rebuilds the played ped afterwards. So one slot read alone becomes a candidate, applied when the played ped changes
// within two minutes. Both can have happened before the first tick that hears of them, so they go by the real time.
std::set<int> g_burst;
ULONGLONG g_burstLast = 0;
int g_candidate = -1;
ULONGLONG g_candidateT = 0;
ULONGLONG g_pedChangeT = 0;   // when the played ped last changed, or first came
bool g_firstPedSeen = false;
std::set<int> g_heldSaves;    // written while a candidate waited: whose stages they get is known once it is decided
constexpr ULONGLONG kAlone = 750, kConfirm = 120000;
void applyLoad(int slot) {
    g_loadedSlot = slot;
    for (int w = 0; w < 2; ++w) {
        auto it = g_slot[w].find(slot);
        g_st[w].phase = it != g_slot[w].end() ? it->second.phase : 0;
        g_st[w].full = it != g_slot[w].end() ? it->second.full * 0.001f : 0.f;
        if (it != g_slot[w].end()) {
            if (it->second.vanilla >= 0) g_st[w].vanilla = it->second.vanilla;
            g_st[w].extra = it->second.extra, g_st[w].mus = it->second.mus;
        } else {
            g_st[w].extra = g_st[w].mus = 0;  // a save from before the mod: the game's own level
        }
        const int muscle = it != g_slot[w].end() && it->second.muscle >= 0 ? it->second.muscle : g_st[w].mus > 0 ? 3 : -1;
        g_muscleKnown[w] = muscle >= 0;
        if (muscle >= 0) g_st[w].muscle = muscle;
    }
    storyForget();
    calForget();
    stuffForget();
    phaseForget();
    g_dress[0] = g_dress[1] = Dress{};
    g_freshUntil = g_now + 12.0;
    g_dirty = true;
    g_shownStage[0] = g_shownStage[1] = -2;
    liveInvalidate(8.0);  // the world was rebuilt: new record objects
    logf("save slot %d loaded: Lucia vanilla %d extra %d muscles +%d, Jason vanilla %d extra %d muscles +%d", slot, g_st[LUCIA].vanilla,
         g_st[LUCIA].extra, g_st[LUCIA].mus, g_st[JASON].vanilla, g_st[JASON].extra, g_st[JASON].mus);
}
void keepStages(int slot) {
    for (int w = 0; w < 2; ++w) g_slot[w][slot] = {g_st[w].vanilla, g_st[w].extra, g_st[w].mus, g_muscleKnown[w] ? g_st[w].muscle : -1, g_st[w].phase, fullOf(w)};
    saveSlots();
}
// At the end of every tick: what a save made before the next one goes with (see addSlotRows). Not while a load may be under way.
void leaveStages() {
    if (!g_evLockInit) return;
    EnterCriticalSection(&g_evLock);
    g_last.ok = g_firstPedSeen && g_candidate < 0 && g_burst.empty();
    if (g_last.file.empty()) g_last.file = g_dir + "saves.ini";
    for (int w = 0; w < 2; ++w) {
        const int v[6] = {g_st[w].vanilla, g_st[w].extra, g_st[w].mus, g_muscleKnown[w] ? g_st[w].muscle : -1, g_st[w].phase, fullOf(w)};
        std::copy(v, v + 6, g_last.v[w]);
    }
    LeaveCriticalSection(&g_evLock);
}
void dropCandidate() {
    g_candidate = -1;
    for (int slot : g_heldSaves) keepStages(slot);
    g_heldSaves.clear();
}
// Called when the played ped changed: a pending load is applied now. first: the session's first one, however long it took to come.
void loadConfirm(bool first = false) {
    if (g_candidate >= 0 && (first || GetTickCount64() - g_candidateT < kConfirm)) applyLoad(g_candidate);
    dropCandidate();
}
void pedChanged() {
    const bool first = !g_firstPedSeen;
    g_pedChangeT = GetTickCount64(), g_firstPedSeen = true;
    loadConfirm(first);
}
void closeBurst() {
    if (g_burst.size() == 1) {
        g_candidate = *g_burst.begin(), g_candidateT = g_burstLast;
        logf("save slot %d read alone: a load if the world reloads", g_candidate);
        if (g_firstPedSeen && g_pedChangeT >= g_candidateT && g_pedChangeT - g_candidateT < kConfirm) loadConfirm();  // it has already
    }
    g_burst.clear();
}
void takeSaveEvents() {
    std::vector<SaveEvent> ev;
    EnterCriticalSection(&g_evLock);
    ev.swap(g_events);
    LeaveCriticalSection(&g_evLock);
    static int lastSaved = -1;
    static double lastSavedAt = -100;
    for (const SaveEvent& e : ev) {
        if (!g_burst.empty() && e.t - g_burstLast > kAlone) closeBurst();
        if (e.load) {
            g_burst.insert(e.slot);
            g_burstLast = e.t;
        } else {
            g_burst.erase(e.slot);  // (read for the writing)
            if (g_candidate == e.slot && e.t - g_candidateT < 5000) dropCandidate();
            if (g_candidate >= 0) g_heldSaves.insert(e.slot);
            else keepStages(e.slot);
            if (e.slot != lastSaved || g_now - lastSavedAt > 5) logf("save slot %d written: stages kept with it", e.slot);
            lastSaved = e.slot, lastSavedAt = g_now;
        }
    }
    const ULONGLONG t = GetTickCount64();
    if (!g_burst.empty() && t - g_burstLast > kAlone) closeBurst();
    if (g_candidate >= 0 && g_firstPedSeen && t - g_candidateT >= kConfirm) dropCandidate();  // the world didn't reload
}

// ============================================================================================
//  Twins: other peds that show the played character's body (the wardrobe's preview)
// ============================================================================================
constexpr uint32_t kPedPoolRva = 0x0ABB6918;
double g_twinScanAt = 0;
double g_otherAt = 0;  // when the other character's body is next compared with its stage
uint32_t charHashOf(int w) { return w == JASON ? kJasonHash : kLuciaHash; }
int g_poolSeen = 0;
uintptr_t poolObject(uintptr_t arr, uint32_t stride, int idx) { return arr + uintptr_t(idx) * stride; }
// The same body: the same controls, the same values (the game's own), and not a plain one.
bool sameBody(const Vec& a, const Vec& b) {
    if (a.size() < 20 || a.size() != b.size()) return false;
    int nonzero = 0;
    for (auto& kv : a) {
        auto it = b.find(kv.first);
        if (it == b.end() || std::fabs(it->second - kv.second) > 1e-3f) return false;
        if (std::fabs(kv.second) > 0.02f) ++nonzero;
    }
    return nonzero >= 5;
}
// A ped's model record (CPed +0x20, as Kerosene's looks.cpp reads it). Jason's and Lucia's models are theirs alone, so
// a ped with the played character's model is that character: the wardrobe's preview, whatever body it was given. The
// body comparison alone missed it when the game's values on the preview weren't the ones last seen on the played ped.
uintptr_t modelRecord(uintptr_t ped) {
    uintptr_t m = 0;
    return ped && rd(ped + 0x20, m) && m > 0x10000 ? m : 0;
}
// A copy of the played ped made with our values already on it: those aren't the game's own.
bool hasOurBody(const Vec& body) {
    if (g_main.written.size() < 5) return false;
    for (auto& w : g_main.written) {
        auto it = body.find(w.first);
        if (it == body.end() || std::fabs(it->second - w.second) > 1e-3f) return false;
    }
    return true;
}
// The other character's model, from its ped (the game's own list of characters), until it is known.
void learnOther(int w) {
    static double at = 0;
    if (g_model[w] || g_now < at) return;
    at = g_now + 2.0;
    const Entity pc = PERSCHAR::_CREATE_PERSISTENT_CHARACTER(charHashOf(w));
    if (!pc.valid()) return;
    const Ped p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc);
    if (!p.valid() || !ENTITY::DOES_ENTITY_EXIST(p)) return;
    g_model[w] = modelRecord(guardedResolve(p.a, p.b));
    if (g_model[w]) logf("%s's model: %llX", whoName(w), (unsigned long long)g_model[w]);
}
void addOther(int w, uintptr_t obj, int slot) {
    for (auto& t : g_others)
        if (t.ped == obj) return;
    Hold h;
    Vec body;
    h.ped = obj, h.model = g_model[w], h.store = storeOf(obj);
    if (!h.store || !readDofs(h.store, body)) return;
    const bool ours = adopt(h, w, body);
    const int stage = stageOf(w);
    logf("%s is here too: ped %llX (pool slot %d), stage %s; the body %s, fat index %.3f", whoName(w), (unsigned long long)obj, slot,
         stage < 0 ? "not known" : kStageName[stage], ours ? "is ours already" : "is the game's", fatIndex(fatOnly(body)));
    g_others.push_back(h);
    g_otherAt = 0;
}
void scanTwins() {
    if (g_now < g_twinScanAt) return;
    g_twinScanAt = g_now + (g_now < g_freshUntil ? 0.2 : 1.0);
    uintptr_t vt = 0, pool = 0, arr = 0;
    uint32_t stride = 0;
    if (!rd(g_main.ped, vt) || !rd(g_base + kPedPoolRva, pool) || !rd(pool, arr) || !rd(pool + 8, stride)) return;
    if (stride < 0x100 || stride > 0x10000) return;
    const uintptr_t model = modelRecord(g_main.ped);
    // drop twins that are gone (or whose place in the pool another ped took)
    for (auto it = g_twins.begin(); it != g_twins.end();) {
        uintptr_t v = 0;
        if (!rd(it->ped, v) || v != vt || modelRecord(it->ped) != it->model || !storeOf(it->ped)) {
            logf("twin %llX gone", (unsigned long long)it->ped);
            it = g_twins.erase(it);
        } else {
            ++it;
        }
    }
    const int other = 1 - g_pedWho;
    learnOther(other);
    int peds = 0;
    for (int i = 0; i < 4096; ++i) {
        const uintptr_t obj = poolObject(arr, stride, i);
        uintptr_t v = 0;
        if (!rd(obj, v)) break;
        if (v != vt) continue;
        ++peds;
        if (obj == g_main.ped) continue;
        if (g_model[other] && g_model[other] != model && modelRecord(obj) == g_model[other]) {
            addOther(other, obj, i);
            continue;
        }
        bool known = false;
        for (auto& t : g_twins) known = known || t.ped == obj;
        if (known) continue;
        Vec body;
        const uintptr_t m = modelRecord(obj);
        const bool byModel = model && m == model;
        if (!readDofs(storeOf(obj), body)) continue;
        const bool same = sameBody(g_main.own, body), ours = byModel && hasOurBody(body);
        if (!byModel && !same) continue;
        Hold h;
        h.ped = obj;
        h.model = m;
        if (ours) h.own = g_main.own, h.written = g_main.written;
        g_twins.push_back(h);
        logf("twin of %s found: ped %llX (pool slot %d, by %s; its body %s, fat index %.3f, the played ped's %.3f)", whoName(g_pedWho),
             (unsigned long long)obj, i, byModel ? "model" : "body", ours ? "is ours already" : same ? "is the game's" : "differs",
             fatIndex(fatOnly(body)), fatIndex(fatOnly(g_main.own)));
    }
    if (peds != g_poolSeen) g_poolSeen = peds;
}
// For the log: every ped in the pool with body controls that could be a copy of the played one (Tools page).
// ---- fitness record (the fitness script's per-character data) ------------------------------------
// The script keeps an object per character: its character hash, 8 bytes on its owner id (the one its statistics are
// reported for), and 68 bytes after the hash (its field 72) a pointer to the record's object, S-8, whose first field is the
// character hash again. Two constants and a pointer back: nothing is judged by the record's values. (Up to 0.28.0 the
// record was looked for by what it held, and two of those guesses were wrong.)
constexpr uint32_t kOwner[2] = {0x25350E5Cu, 0xB3634B85u};  // Jason, Lucia
static_assert(JASON == 0 && LUCIA == 1, "kOwner's order");
// Places in p[0..n) with a character hash and its owner id two fields on. A page that can't be read is passed over.
size_t scanPairs(const uint32_t* p, size_t n, uintptr_t* out, size_t cap) {
    size_t k = 0, i = 0;
    while (i + 2 < n && k < cap) {
        __try {
            for (; i + 2 < n && k < cap; ++i) {
                const uint32_t v = p[i];
                if ((v == kLuciaHash && p[i + 2] == kOwner[LUCIA]) || (v == kJasonHash && p[i + 2] == kOwner[JASON])) out[k++] = uintptr_t(p + i);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            const uintptr_t next = (uintptr_t(p + i + 2) & ~uintptr_t(0xFFF)) + 0x1000;  // p[i] or p[i + 2] faulted
            i = std::max(i + 1, size_t((next - uintptr_t(p)) / 4));
        }
    }
    return k;
}
// ---- the live fitness record: the game's own level, held at Max -------------------------------------------------
// S: the record (S+0 character hash, +4 body-type id, +8 fat level, +12 pending -1/0/+1, +20 muscle level), the
// fields of a script object whose 8-byte header is at S-8; the character object's field 72 points at S-8. Found by a
// background search after the start and after every load; checked every second.
constexpr int kHigh = 2;
constexpr uint32_t kFatLevelStat = 0x9C0E774Cu;  // the fitness script's fat level report (0..3)
struct LiveRec { volatile uintptr_t S = 0; uint64_t header = 0; uintptr_t object = 0; };
LiveRec g_rec[2];
double g_findAt = 4.0;                // when to look next (g_now)
volatile LONG g_findBusy = 0, g_findDone = 0, g_findStop = 0;
HANDLE g_findThread = nullptr;
// objects: character objects seen; bad: those whose record doesn't look like one (badAt/badF: the last such); where: 1 the
// script heap, 2 near the last place, 3 all memory; heap: what the game's pointer to the script heap holds.
struct FindOut {
    uintptr_t S[2];
    uint64_t header[2];
    uintptr_t object[2];  // the character object's hash
    uint32_t time[2];
    size_t objects, bad;
    uintptr_t badAt, heap;
    uint32_t badF[6];
    uint64_t bytes, skipped;
    DWORD ms;
    int where;
} g_findOut;
// The script heap: the game keeps a pointer to it (1.0.2.1; the records were 1.3 MB on from it, in one region of 13 MB).
constexpr uint32_t kScriptHeap = 0x098C41B0;
constexpr uintptr_t kHeapBack = 4u << 20, kHeapOn = 64u << 20;
// The script heap is looked through first, then the neighbourhood of where a record last was (kept in state.ini): a
// fraction of a second against many for the whole process, which is only searched when those find nothing.
uintptr_t g_findHint = 0;  // (declared extern above)
constexpr uintptr_t kNear = 256u << 20;
int g_findWho = -1;                   // whose record is wanted: the played character's
int g_findFails = 0;
double g_fullAt = 0;                  // before this only the script heap is looked through (g_now)
bool g_findFull = false;              // the running search: all of it

int ownerWho(uint32_t ch) { return ch == kOwner[LUCIA] ? LUCIA : ch == kOwner[JASON] ? JASON : -1; }
bool recRead(uintptr_t S, uint32_t* f, int n, uint64_t* header) {
    __try {
        for (int i = 0; i < n; ++i) f[i] = reinterpret_cast<const volatile uint32_t*>(S)[i];
        if (header) *header = *reinterpret_cast<const volatile uint64_t*>(S - 8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool recPut(uintptr_t a, uint32_t v) {
    __try {
        *reinterpret_cast<volatile uint32_t*>(a) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// The record of w as it should look (body id not checked: the nightly update sets the level before the id).
bool recOk(int w, uint32_t* f) {
    const uintptr_t S = g_rec[w].S;
    uint64_t h = 0;
    if (!S || !recRead(S, f, 6, &h)) return false;
    const uint32_t pend = f[3];
    return h == g_rec[w].header && f[0] == charHashOf(w) && f[2] <= 3 && f[5] <= 4 && f[1] <= 20 &&
           (pend == 0 || pend == 1 || pend == 0xFFFFFFFFu);
}

// ---- the skin ---------------------------------------------------------------------------------------------------
// The kit is named in the fitness table's row of the body id (+4; game+9E24FD8 -> +30:
// the character's hash, +4C rows, +50 the rows, 24 bytes each). The fitness script puts the row's kit on at a load, a change of
// level, or in the wardrobe / after a sleep when a timer of kind 6 waits in the character's list (S+104: object, +8 its data, +16 how
// many; the data: +8 room, +16 bytes of each, 8 bytes {time, kind} from +40). So: the row names the kit, and such a timer is put in.
constexpr uint32_t kFitnessTable = 0x09E24FD8;
std::string g_skinText = "not known yet";
uintptr_t skinRows(int who) {
    uintptr_t set = 0, at = 0, rows = 0;
    const uint32_t count = who == LUCIA ? 17 : 16;
    if (!rd(g_base + kFitnessTable, set) || !set || !rd(set + 0x30, at) || !at) return 0;
    for (uintptr_t a = at; a < at + 0x4000; a += 4) {
        uint32_t ch = 0, n = 0;
        if (!rd(a, ch)) return 0;
        if (ch != charHashOf(who) || !rd(a + 0x4C, n) || n != count || !rd(a + 0x50, rows) || !rows) continue;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t r[6] = {};
            if (!rd(rows + i * 24, r) || r[0] != i || !kitOf(who, r[1])) return 0;
        }
        return rows;
    }
    return 0;
}
// Every row the game's own but that of the body id, which names the wanted kit (0: that one too).
void skinPut(int who, uintptr_t rows, int id, uint32_t kit) {
    for (int i = 0; rows && i < (who == LUCIA ? 17 : 16); ++i) {
        const uint32_t to = i == id && kit ? kit : kRowKits[who][i];
        uint32_t now = 0;
        if (rd(rows + size_t(i) * 24 + 4, now) && now != to) recPut(rows + size_t(i) * 24 + 4, to);
    }
}
// Her list of timers: is one of kind 6 in it? add: put one in. -1: it doesn't look like the list.
int skinPending(uintptr_t S, bool add) {
    uintptr_t list = 0, data = 0;
    uint32_t n = 0, room = 0, each = 0;
    if (!rd(S + 104, list) || !rd(list + 8, data) || !rd(list + 16, n) || !rd(data + 8, room) || !rd(data + 16, each)) return -1;
    if (each != 8 || room < 4 || room > 64 || n > room) return -1;
    uint32_t seen = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t t[2] = {};
        if (!rd(data + 40 + i * 8, t) || t[1] > 10 || (seen >> t[1] & 1)) return -1;  // (eleven kinds, each once)
        seen |= 1u << t[1];
    }
    if (seen >> 6 & 1) return 1;
    if (!add) return 0;
    if (n >= room) return -1;
    return recPut(data + 40 + n * 8, 0) && recPut(data + 44 + n * 8, 6) && recPut(list + 16, n + 1) ? 1 : -1;
}
// ---- calories at the game's Max ----
// The table's fat levels: +1C how many (4), +20 the rows, 24 bytes each: +8 the calories for a gain (76), +12 for a loss (-5),
// +20 1: can't lose (Low), 2: can't gain (Max). The script asks the row for its notices, the app and the night. The calories are
// the record's +16 (-50..125, food and workouts).
constexpr int kDayTimer = 2;      // in the character's list from the first food or workout of a day on; the night takes it out
uintptr_t g_calAt[2] = {};        // the character's entry in the table
uintptr_t calRowAt(int who, uintptr_t a) {  // the rows, if that is the entry
    uint32_t ch = 0, n = 0, m = 0;
    uintptr_t rows = 0;
    if (!a || !rd(a, ch) || ch != charHashOf(who) || !rd(a + 0x1C, n) || n != 4 || !rd(a + 0x4C, m) || m != (who == LUCIA ? 17u : 16u) || !rd(a + 0x20, rows) || !rows) return 0;
    for (uint32_t i = 0; i < 4; ++i) {
        uint32_t r[6] = {};
        if (!rd(rows + i * 24, r) || int32_t(r[2]) <= 0 || int32_t(r[2]) > 125 || int32_t(r[3]) >= 0) return 0;
        if (r[5] != 0 && r[5] != (i == 0 ? 1u : i == 3 ? 2u : 0u)) return 0;
    }
    return rows;
}
uintptr_t calRows(int who) {
    if (const uintptr_t r = calRowAt(who, g_calAt[who])) return r;
    uintptr_t set = 0, at = 0;
    g_calAt[who] = 0;
    if (!rd(g_base + kFitnessTable, set) || !set || !rd(set + 0x30, at) || !at) return 0;
    for (uintptr_t a = at; a < at + 0x4000; a += 4) {
        uint32_t ch = 0;
        if (!rd(a, ch)) return 0;
        if (ch != charHashOf(who)) continue;
        if (const uintptr_t r = calRowAt(who, a)) { g_calAt[who] = a; return r; }
    }
    return 0;
}
bool calOpen(int who, int end, bool open) {  // end 0: Low, 1: Max. True: the row is as asked for
    uint32_t v = 0;
    const uintptr_t rows = calRows(who), row = rows + (end ? 3 * 24 : 0);
    const uint32_t to = open ? 0 : end ? 2 : 1;
    return rows && rd(row + 20, v) && (v == to || recPut(row + 20, to));
}
bool g_calTouched[2][2] = {};
void calClose() {  // the game's own flags back
    for (int w = 0; w < 2; ++w)
        for (int end = 0; end < 2; ++end)
            if (g_calTouched[w][end]) calOpen(w, end, false), g_calTouched[w][end] = false;
}
struct CalSeen { uintptr_t S = 0; float food = 0; int fat = 0, muscle = 0, id = 0; bool day = false, lock = false; } g_cal[2];
void calForget() { g_cal[0] = g_cal[1] = CalSeen{}; }
bool dayTimer(uintptr_t S) {
    uintptr_t list = 0, data = 0;
    uint32_t n = 0, kind = 0;
    if (!rd(S + 104, list) || !rd(list + 8, data) || !rd(list + 16, n) || n > 64) return true;
    for (uint32_t i = 0; i < n; ++i)
        if (!rd(data + 44 + i * 8, kind) || kind == uint32_t(kDayTimer)) return true;
    return false;
}
// The night's step the game has none for: its message (shown as the wardrobe or a sleep dresses the character anew: the object's
// field 104, the way it went) and that dressing.
void calStep(int w, int by, float food) {
    State& st = g_st[w];
    st.extra += by, g_dirty = true;
    uint32_t hash = 0, way = 1;
    const uintptr_t at = g_rec[w].object;
    const bool told = at && rd(at, hash) && hash == charHashOf(w) && rd(at + 100, way) && way + 1 <= 2 && recPut(at + 100, uint32_t(by)) && skinPending(g_rec[w].S, true) == 1;
    logf("%s: the day ended at the game's %s with a %s (%.1f): extra %d, stage %s%s", whoName(w), kVanillaName[std::max(0, st.vanilla)], by > 0 ? "surplus" : "deficit", food, st.extra,
         kStageName[std::max(0, stageOf(w))], told ? "" : " (the game's message couldn't be asked for)");
}
void calTick() {
    static double at = 0;
    static int told[2][2] = {{-1, -1}, {-1, -1}};
    if (!g_enabled) { calClose(), calForget(); return; }
    const bool look = g_now >= at;
    if (look) at = g_now + 1.0;
    for (int w = 0; w < 2; ++w) {
        uint32_t r[6], f[8];
        CalSeen& c = g_cal[w];
        const bool ok = recOk(w, r) && recRead(g_rec[w].S, f, 8, nullptr);
        for (int end = 0; look && end < 2; ++end) {  // at the last stage of an end nothing further, as the game has it at its own
            const bool open = ok && g_st[w].vanilla >= 0 && stageOf(w) != (end ? kStages - 1 : kLowest);
            if (!open && !g_calTouched[w][end]) continue;
            const bool done = calOpen(w, end, open);
            if (told[w][end] != int(done)) logf("%s: calories at the game's %s: %s", whoName(w), end ? "Max" : "Low", done ? end ? "a surplus counts" : "a deficit counts" : "its table isn't as known: no stages beyond it by themselves");
            told[w][end] = done, g_calTouched[w][end] = open && done;
        }
        if (!ok) { c = CalSeen{}; continue; }
        if (g_candidate >= 0 || !g_burst.empty()) continue;  // a load? decided first
        float food = 0;
        uint32_t lock = 0;
        memcpy(&food, &f[4], 4);
        if (g_rec[w].object) rd(g_rec[w].object + 76, lock);
        const CalSeen now{g_rec[w].S, food, int(f[2]), int(f[5]), int(f[1]), dayTimer(g_rec[w].S), int32_t(lock) > 0};
        // (a workout can end on 0 too: only the day's end takes the timer out; a muscle level can be lost with it)
        if (c.S == now.S && c.fat == now.fat && (now.fat == 0 || now.fat == kVanillaMax) && food == 0 && c.day && !now.day && !c.lock && f[3] == 0 && (now.muscle == c.muscle || now.muscle == c.muscle - 1)) {
            uint32_t r3[6] = {};
            const uintptr_t rows = calRowAt(w, g_calAt[w]);
            const int stage = stageOf(w);
            if (!rows || !rd(rows + size_t(now.fat) * 24, r3)) {
            } else if (now.fat == kVanillaMax) {
                if (c.food >= float(int(r3[2])) && stage < kStages - 1) calStep(w, 1, c.food);
            } else if (c.food < float(int(r3[3]))) {
                if (g_st[w].extra > 0 || stage != kLowest) calStep(w, -1, c.food);
            } else if (c.id == 16 && g_st[w].extra < 0 && c.food >= float(int(r3[2]) + 20)) {  // Enhanced: the game has no gain there
                calStep(w, 1, c.food);
            }
        }
        c = now;
    }
}
// ---- the stuffed belly: eating and digesting ----
// The record's food (S+16) goes up with every bite, as far as 125; so do the amounts of its list of meals (S+64: +8 an array, +16 how many;
// entries of 12 bytes from +28 on: item, time, amount), which the game empties now and then. Workouts take from the food, the day's end sets
// it to 0 (and takes the timer out). Digested by the game's clock, so sleeping and waiting count.
constexpr float kFullFood = 120.f;  // what fills an empty belly: twelve protein shakes, six chocolate bars
float g_stuffHours = 8.f;          // from full to empty
struct FoodSeen { uintptr_t S = 0; float food = 0, meals = 0; } g_food[2];
int64_t g_stuffClock = -1;  // the game's time at the last look, in minutes
void stuffForget() { g_food[0] = g_food[1] = FoodSeen{}, g_stuffClock = -1, g_stuffShown[0] = g_stuffShown[1] = -1; }
float mealsOf(uintptr_t S) {
    uintptr_t list = 0, at = 0;
    int32_t n = 0, len = 0, stride = 0;
    if (!rd(S + 64, list) || !list || !rd(list + 8, at) || !at || !rd(list + 16, n) || !rd(at + 8, len) || !rd(at + 16, stride) || stride != 12 || n < 0 || n > len || len > 64) return 0;
    float sum = 0;
    for (int i = 0; i < n; ++i) {
        float x = 0;
        if (rd(at + 0x28 + size_t(i) * 12 + 8, x) && std::isfinite(x) && x > 0) sum += x;
    }
    return sum;
}
// What was eaten between two looks at one record; dayEnds: its timer is gone.
float eaten(const FoodSeen& was, const FoodSeen& now, bool dayEnds) {
    if (!was.S || was.S != now.S) return 0;
    const float food = dayEnds && now.food == 0 ? 0.f : now.food - was.food;
    const float up = std::max(food, now.meals - was.meals);
    return up > 0.01f ? std::min(up, kFullFood) : 0.f;
}
// The food stops at 125, and few items go into the list: past that a bite can't be told by the record. So the script that gives an item's
// effects to a character also adds the food of each bite to a number of ours, whatever the record does with it.
#include "eat_count.inc"
volatile float* g_eatSum = nullptr;  // in memory of its own that is never given back: the script may be on its way there when we go; 8 bytes on, whose it was
uint8_t g_eatTheirs[sizeof kEatOurs] = {}, g_eatOurs[sizeof kEatOurs] = {};
bool g_eatIn = false;
uint64_t fnv1a(const uint8_t* b, size_t n, uint64_t h = 0xCBF29CE484222325ull);
bool gymPut(uintptr_t a, const uint8_t* b, size_t n);
uintptr_t scriptAt(uint32_t name);
extern const uint32_t kEatScript;
void eatMake(uint64_t number) {  // the number's address, stored as the script's operands are
    memcpy(g_eatOurs, kEatOurs, sizeof kEatOurs);
    for (int i = 0; i < 8; ++i) g_eatOurs[kEatNumber + i] = uint8_t(uint8_t(number >> (8 * i)) * 0x65) ^ uint8_t((((8 + i) & 15) << 4) | ((5 ^ i) & 15));
}
// 1: ours stands there now, 0: the game's does, -1: another script.
int eatPut(uintptr_t code, bool on) {
    uint8_t now[sizeof kEatOurs];
    if (!peek(code + kEatAt, now, sizeof now)) return -1;
    const bool ours = !memcmp(now, g_eatOurs, sizeof now), theirs = fnv1a(now, sizeof now) == kEatTheirs;
    if (!ours && !theirs) return -1;
    if (theirs) memcpy(g_eatTheirs, now, sizeof now);
    if (ours != on) gymPut(code + kEatAt, on ? g_eatOurs : g_eatTheirs, sizeof now);
    return on ? 1 : 0;
}
void eatSet(bool on) {
    static bool said = false;
    if (on && !g_eatSum) {
        g_eatSum = static_cast<volatile float*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_eatSum) return;
        eatMake(uint64_t(reinterpret_cast<uintptr_t>(g_eatSum)));
    }
    if (!g_eatSum) return;
    const uintptr_t at = scriptAt(kEatScript);
    uintptr_t code = 0;
    const int is = at && rd(at + 0xE8, code) && code ? eatPut(code, on) : 0;
    g_eatIn = is == 1;
    if (is < 0 && on && !said) said = true, logf("stuffed belly: the fitness script isn't as known: bites count only while the calories have room");
}
// Who got it: one can feed the other, whoever is played. The character's object has the name's hash 12 bytes in.
int eaterOf(uintptr_t object, int played) {
    uint32_t name = 0;
    if (object && rd(object + 12, name)) for (int w = 0; w < 2; ++w) if (name == (w == JASON ? kJasonHash : kLuciaHash)) return w;
    return played;
}
float digested(float full, float minutes, float hours) { return std::max(0.f, full - minutes / (60.f * std::max(1.f, hours))); }
int64_t dayNumber(int y, int m, int d) {  // days since 1970
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = int(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
int64_t gameMinutes() {
    const int y = vh::invoke<int>(0x73B5B7451EC9235Dull), m = vh::invoke<int>(0x86154E53D2BB1703ull), d = vh::invoke<int>(0x3ABB7F5A20D02869ull);
    const int h = vh::invoke<int>(0x3D4E6E6637D30DF7ull), n = vh::invoke<int>(0x47DC2440B1E9DDCEull);
    if (y < 1970 || y > 2200 || d < 1 || d > 31 || h < 0 || h > 23 || n < 0 || n > 59) return -1;
    for (int from : {1, 0})  // (the game counts the months from 0 or 1: only the steps between two looks matter here)
        if (m >= from && m <= 11 + from) return (dayNumber(y, m + 1 - from, d) * 24 + h) * 60 + n;
    return -1;
}
bool dayTimer(uintptr_t S);
void stuffMove(int w, float dt) {  // the body follows in a second or a few, never at once
    const bool edit = g_stuffEdit == w && w == g_pedWho;
    const float to = edit ? 1.f : g_stuffOn ? g_st[w].full : 0.f;
    float& at = g_stuffShown[w];
    if (at < 0) at = edit ? g_st[w].full : to;
    if (edit) g_stuffQuick[w] = true;
    const float most = (g_stuffQuick[w] ? 0.8f : 0.15f) * dt;
    at += std::max(-most, std::min(most, to - at));
    if (!edit && at == to) g_stuffQuick[w] = false;
}
void stuffTick() {
    static double lookAt = 0, last = 0;
    const float dt = float(std::min(0.1, std::max(0.0, g_now - last)));
    last = g_now;
    for (int w = 0; w < 2; ++w) stuffMove(w, dt);
    if (g_now < lookAt && lookAt - g_now < 1.0) return;
    lookAt = g_now + 0.25;
    eatSet(true);
    const float bites = g_eatIn && std::isfinite(*g_eatSum) ? std::min(float(*g_eatSum), kFullFood) : 0.f;  // (workouts take from it as well)
    const int eater = g_eatIn ? eaterOf(uintptr_t(*reinterpret_cast<volatile uint64_t*>(g_eatSum + 2)), g_pedWho) : -1;
    if (g_eatIn) *g_eatSum = 0;
    if (g_candidate >= 0 || !g_burst.empty() || g_now < g_freshUntil) { g_food[0] = g_food[1] = FoodSeen{}, g_stuffClock = -1; return; }  // a load
    const int64_t clock = gameMinutes(), gone = clock >= 0 && g_stuffClock >= 0 ? clock - g_stuffClock : 0;
    if (clock >= 0) g_stuffClock = clock;
    for (int w = 0; w < 2; ++w) {
        uint32_t r[6];
        FoodSeen now;
        const float was = g_st[w].full;
        if (gone > 0 && gone < 60 * 24 * 14) g_st[w].full = digested(was, float(gone), g_stuffHours);
        if (recOk(w, r)) now.S = g_rec[w].S, memcpy(&now.food, &r[4], 4), now.meals = mealsOf(now.S);
        const float up = std::max(now.S && std::isfinite(now.food) ? eaten(g_food[w], now, !dayTimer(now.S)) : 0.f, w == eater ? bites : 0.f);
        if (up > 0.01f) {
            g_st[w].full = std::min(1.f, g_st[w].full + up / kFullFood);
            logf("%s: ate %.1f (food %.1f -> %.1f): %.0f%% full%s", whoName(w), up, g_food[w].food, now.food, g_st[w].full * 100, w == g_pedWho ? "" : ", not the one played");
        }
        g_food[w] = now;
        if (g_st[w].full != was) g_dirty = true;
    }
}
double g_skinAt = 0;
bool missionHolds(int w);
bool g_pendOurs[2] = {};  // the waiting change was asked for here: it needn't wait for the wardrobe
// The levels the body was dressed for: the record's, unless a change of the game's own still waits.
void dressTick(int w, uintptr_t ped) {
    uint32_t f[6];
    if (!recOk(w, f) || f[1] > 16 || f[3] != 0) return;
    const int waits = skinPending(g_rec[w].S, false);
    if (waits != 1) g_pendOurs[w] = false;
    Dress& d = g_dress[w];
    if (d.muscle < 0 && ped && ped == g_main.ped && kitsRead(w) && f[1] < 16)
        if (const Kit* k = wornKit(w, ped); k && k->kit != kRowKits[w][f[1]]) g_main.own.clear(), g_main.written.clear();  // looked at again, now that this is known
    if (waits != 1 || g_pendOurs[w]) { d.muscle = int(f[5]), d.fat = f[5] > 3 ? 0 : int(f[2]), d.ours = g_st[w].mus; return; }
    if (d.muscle >= 0) return;
    d.muscle = int(f[5]), d.fat = f[5] > 3 ? 0 : int(f[2]), d.ours = g_st[w].mus;  // first seen with one waiting: the nearest levels with the kit that is worn
    const Kit* k = ped ? wornKit(w, ped) : nullptr;
    int best = 99;
    for (int i = 0; k && i < 17; ++i)
        if (const int off = std::abs(i / 4 - int(f[5])) + std::abs(i % 4 - int(f[2])); kRowKits[w][i] == k->kit && off < best) best = off, d.muscle = i / 4, d.fat = i % 4;
}
void skinTick(int who, uintptr_t ped) {
    static uint64_t asked = 0;  // once for each wish: the story may put its own on
    dressTick(who, ped), dressTick(1 - who, 0);
    if (g_now < g_skinAt) return;
    g_skinAt = g_now + 0.5;
    uint32_t f[6];
    const Kit* const worn = wornKit(who, ped);
    if (!recOk(who, f) || f[1] > 16 || !worn) return;
    const int id = int(f[1]);
    g_skinText = worn->name;
    const uint32_t own = kRowKits[who][id];
    uint32_t want = own;
    if (g_enabled && kitsRead(who)) {
        const int level = shownLevel(who);
        const bool shown = who == g_pedWho && (g_previewMuscle || (g_edit.on && g_edit.who == who && g_edit.set == MUSCLE));
        const int ours = shown ? shownOurs(who) : g_muscleOn && g_st[who].mus > 0 && f[5] >= 3 ? g_st[who].mus + 4 : 0;  // the row is for the next dressing
        want = level > 3 ? mapKit(who, level > 4 ? M_STEROIDS : M_ENHANCED) : wantedKit(who, level >= 0 ? level : int(f[5]), ours, shownStage(who));
    }
    if (id == 16 && worn->map == M_STEROIDS && !g_previewMuscle && !g_preview && !g_edit.on && missionHolds(who)) want = worn->kit;  // the story's look stays on when a stage of ours has her dressed anew
    if (!want) want = own;
    static bool touched[2] = {true, true};  // (from before an Insert, perhaps)
    if (want == own && !touched[who] && (worn->kit == own || id == 16)) return;
    const uintptr_t rows = skinRows(who);
    static bool said = false;
    if (!rows) {
        if (!said) said = true, logf("skin: the fitness table isn't as known: the skin stays as it is");
        g_skinText += " (can't be changed)";
        return;
    }
    skinPut(who, rows, id, want == own ? 0 : want);
    touched[who] = want != own;
    if (worn->kit == want || (id == 16 && want == own)) { asked = 0; return; }
    const uint64_t wish = (uint64_t(want) << 8 | uint64_t(id)) ^ uint64_t(ped) << 24;
    const int waits = skinPending(g_rec[who].S, false);
    if (waits == 1 && (g_previewMuscle || g_preview)) g_pendOurs[who] = true;  // a preview doesn't wait for the wardrobe
    if (waits == 0 && asked != wish) {
        asked = wish;
        const int now = f[3] == 0 ? skinPending(g_rec[who].S, true) : 0;
        g_pendOurs[who] = now == 1;
        logf("skin: %s asked for at body id %d (now %s): %s", kitOf(who, want)->name, id, worn->name, now == 1 ? "comes in a moment" : "couldn't be asked for");
    } else if (waits == 0 && id == 16) {
        g_skinText += " (the story's)";
    }
}
void muscleForget();
// Another mod holding the level (Kerosene's Lock Current Strength writes it back every 0.75 s, issue 13): the game's level
// moved up again within moments of the mod's own write is no workout. The mod then leaves the level to it for a while.
constexpr double kBounce = 3.0, kLeaveFor = 60.0;
double g_musPutAt[2] = {-1e9, -1e9}, g_musLeaveUntil[2] = {};
bool g_musHeldSaid[2] = {};
// Making Gainz: her level before the mission, for the montage's end (the game steps the muscles up through it). Low: the game's
// Enhanced; any other level gains 3 (Medium: Enhanced, High: Enhanced + 1 ...), up to the last.
// Taken until the story first steps her muscles up (the mission's script can be there from a load on, so that alone says nothing).
constexpr double kStoryGap = 120.0;  // a step this long without the story: over
int g_montFrom[2] = {-1, -1};
bool g_montStepped[2] = {};
double g_storyAt[2] = {-1e9, -1e9};
// The montage's scenes, counted as the story weight loss counts them (0 at its start: the fat drop, or the first muscle step in a
// scene), with or without fat stages. The game's own steps (from Low): Medium at 0, High about 4, Max 8, Enhanced 16. Ours come
// the same way while the game has her at Max: one level more at 4, two at 8, the third with Enhanced.
struct Mont { bool on = false; int scenes = 0, musBefore = -1; double at = 0, done = -1e9; bool guess = false, known = false; } g_mont;
constexpr int kMontStep1 = 4, kMontStep2 = 8;
// ---- the game's own levels set by hand (Tools) ----
// The record takes the levels, and a timer of kind 6 has her dressed for them as after a change of the game's own.
bool setGameLevels(int w, int muscle, int fat, bool quiet = false) {  // -1: as it is; quiet: the caller says what was done
    uint32_t f[6];
    if (w < 0 || !recOk(w, f)) return notifyf("The Game Record isn't found yet"), false;
    if (f[3] != 0) return notifyf("The game is changing the level itself: try again after a sleep"), false;
    const bool byHand = fat >= 0 && fat < kVanillaMax;
    if (muscle < 0) muscle = std::min(int(f[5]), fat > 0 ? 3 : 4);
    if (fat < 0) fat = muscle > 3 ? 0 : int(f[2]);
    const uintptr_t S = g_rec[w].S;
    const uint32_t id = muscle > 3 ? 16u : uint32_t(muscle * 4 + fat);
    if (skinPending(S, true) != 1) return notifyf("Can't be set: the game's list isn't as known"), false;
    const bool ok = recPut(S + 4, id) && recPut(S + 8, uint32_t(fat)) && recPut(S + 20, uint32_t(muscle)) && (muscle == int(f[5]) || recPut(S + 24, 0));
    storyForget();  // not the story's doing
    muscleForget();
    calForget();
    phaseForget();
    if ((byHand && g_st[w].extra != 0) || (fat > 0 && g_st[w].extra < 0)) g_st[w].extra = 0, g_dirty = true;  // the added ones go on from Max
    g_musPutAt[w] = g_now, g_musLeaveUntil[w] = 0;  // a lock moving it back is no gain; tried again
    if (muscle != 3) g_st[w].mus = 0, g_dirty = true;
    g_pendOurs[w] = true;
    g_skinAt = 0;
    logf("%s: the game's levels set by hand: muscle %d -> %d, fat %d -> %d, body id %u -> %u%s", whoName(w), int(f[5]), muscle, int(f[2]), fat, f[1], id, ok ? "" : " (failed)");
    if (!quiet) notifyf("%s: Muscle Level %d, Fat %s. The body follows in a moment", whoName(w), muscle + 1, kVanillaName[fat]);
    return ok;
}
uintptr_t scriptAt(uint32_t name);
extern bool g_cutscene;
int g_fifthTest = -1;  // the offline tests' answer
int g_gymTest = -1;    // the same, for the mission's script
// ---- muscle stages: the game's workouts counted on past its Max --------------------------------------------------
// The record: S+20 the muscle level, S+24 the points of the workout, S+28 the sections of the ring. Three sections at a level below the top
// make the game raise it and begin at 0. At the top they only go 2 -> 3 and, with the next window, back to 2: there a stage of ours is
// added and the ring begun anew, as the game does. Skipped workouts take sections; from 0 the game takes a level and leaves 2: with
// stages of ours that is undone and one of them goes. The body changes at the next dressing (a timer of kind 6), as with the game's.
// Lucia, after the steroid mission, gets the game's fifth level (id 16) from a full ring at fat Low. That level can't gain fat, so it is
// told as a stage of ours at the game's Max; only while the story wants it (the object's field 80 set, or its mission) it stays.
extern double g_healthUndo[2];
struct MusSeen { uintptr_t S = 0; int muscle = 0, fat = 0, id = 0, steps = 0, before = -1; double at = 0; } g_mus[2];
void muscleForget() { g_mus[0] = g_mus[1] = MusSeen{}; }
constexpr uint32_t kGymMission = 0x931FA321;
bool inGym() { return g_gymTest >= 0 ? g_gymTest != 0 : scriptAt(kGymMission) != 0; }
bool fifthOpen() {  // the story has opened the fifth level: MISC::_CONDITION_IS_ACTIVE, as the fitness script asks it
    static double at = -10;
    static bool open = false;
    if (g_fifthTest >= 0) return g_fifthTest != 0;
    if (g_now - at > 2.0 || g_now < at) at = g_now, open = vh::invoke<BOOL>(0xD0D3FDB70A5FEE95ull, 2344900739u) != 0;
    return open;
}
bool missionHolds(int w) {
    int32_t lock = 0;
    if (g_rec[w].object && rd(g_rec[w].object + 76, lock) && lock > 0 && lock < 100) return true;
    return w == LUCIA && scriptAt(kGymMission) != 0;
}
// How far her stages go: Jason 10; Lucia 10, 11 once she has had the game's fifth level (the story gives it before it opens it to the workouts).
int topOpen(int w, int muscle) { return w == LUCIA && (muscle > 3 || fifthOpen() || g_st[w].phase) ? topStage(LUCIA) : kMuscleStages - 1; }
// Lucia's fifth level is the story's until the story opens it to the workouts (that comes after the buffed phase): right after the montage
// neither the lock nor the mission's script need be there yet (seen 2026-12-21: 5 minutes after it, with Jason played).
bool storyHolds(int w) { return missionHolds(w) || (w == LUCIA && g_cutscene); }
bool storyEnhanced(int w) { return storyHolds(w) || (w == LUCIA && !fifthOpen() && !(g_unlock && g_st[w].phase)); }  // her fifth level: the story's?
int muscleLevel(int w) {  // 1 to 11: the game's own five, ours on top of its fourth
    const State& s = g_st[w];
    const int own = std::max(0, std::min(4, s.muscle)) + 1;
    return g_muscleOn && own >= 4 && s.mus > 0 ? std::max(own, s.mus + 4) : own;
}
std::string muscleText(int w) { return "Level " + std::to_string(muscleLevel(w)); }
// Her object's byte 99: the game saw the fifth level open to her (asked at fat Low only) and gives it from then on, with fat too, where it has no
// body for it and stops in the middle, without the popup. Cleared while she has fat: the ring fills as at any top level then.
void fifthOnlyLean(const uint32_t* f) {
    uint32_t hash = 0, bytes = 0;
    const uintptr_t at = g_rec[LUCIA].object;
    if (f[2] == 0 || f[5] != 3 || !at || !rd(at, hash) || hash != kLuciaHash || !rd(at + 92, bytes) || bytes >> 24 != 1) return;
    static int said = 0;
    if (recPut(at + 92, bytes & 0x00FFFFFFu) && said++ < 5) logf("Lucia: the game's fifth level isn't given with fat");
}
void muscleTick(int w) {
    MusSeen& m = g_mus[w];
    uint32_t f[8] = {};
    if (!g_enabled || !g_muscleOn || g_candidate >= 0 || !recOk(w, f) || !recRead(g_rec[w].S, f, 8, nullptr)) { m = MusSeen{}; return; }
    if (f[3] != 0 || f[7] > 4) return;
    if (w == LUCIA) fifthOnlyLean(f);
    const uintptr_t S = g_rec[w].S;
    State& st = g_st[w];
    const int muscle = int(f[5]), fat = int(f[2]), id = int(f[1]), steps = int(f[7]);
    const MusSeen was = m;
    const bool same = was.S == S, moved = same && (was.muscle != muscle || was.id != id);
    if (muscle <= 3 && id != muscle * 4 + fat) return;  // halfway through a change
    if (!same) g_montFrom[w] = -1, g_montStepped[w] = false;
    const bool story = storyHolds(w);
    if (story) g_storyAt[w] = g_now;
    else if (g_montStepped[w] && !(w == LUCIA && g_mont.on) && g_now - g_storyAt[w] > kStoryGap) g_montStepped[w] = false;
    if (same && story && !g_montStepped[w] && muscle > was.muscle && muscle <= 4) {
        g_montStepped[w] = true;
        logf("%s: the story steps her muscles up: level %d before it", whoName(w), g_montFrom[w]);
    }
    if (w == LUCIA && g_mont.on) g_montStepped[w] = true;
    if (!g_montStepped[w] && muscle <= 3) g_montFrom[w] = muscle < 3 ? muscle + 1 : 4 + st.mus;
    // Levels are lost in a sleep, which is a scene too: told from the story's once it is over.
    if (same && was.muscle == 3 && muscle < 3 && st.mus > 0 && g_cutscene && !missionHolds(w)) return;
    // Once the game has found the fifth level open to her at fat Low, it gives it with fat too until it is started anew, though it has no
    // such body: the id is 0 then. Always a full ring that isn't counted yet.
    const bool noBody = muscle > 3 && id != 16;
    m = MusSeen{S, muscle, fat, id, steps, was.before, same && !moved ? was.at : g_now};
    if (!same) {
        m.before = -1;
        if (st.mus > 0 && muscle < 3) logf("%s: muscle stages dropped: the game's level is below Max", whoName(w)), st.mus = 0, g_dirty = true;
        if (!noBody) return;
    }
    if (w == LUCIA && same && g_mont.on && muscle == 3 && id == 12 + fat && g_montFrom[w] > 0) {  // the montage at the game's Max
        const int end = std::min(topStage(w), g_montFrom[w] + 3);  // the last one always with Enhanced
        const int want = std::max(g_montFrom[w], g_mont.scenes >= kMontStep2 ? end - 1 : g_mont.scenes >= kMontStep1 ? end - 2 : 0);
        if (want - 4 > st.mus) {
            const int from = st.mus;
            st.mus = want - 4, g_dirty = true, g_skinAt = 0;
            skinPending(S, true);
            logf("%s: muscles by the montage, scene %d: stage %d -> %d", whoName(w), g_mont.scenes, from + 4, st.mus + 4);
        }
    }
    if (muscle > 3 && g_now < g_musLeaveUntil[w]) return;  // left to the other mod for now
    const bool bounced = g_now - g_musPutAt[w] < kBounce;
    auto leave = [&] {
        g_musLeaveUntil[w] = g_now + kLeaveFor, m.at = g_now;
        if (!g_musHeldSaid[w]) {
            g_musHeldSaid[w] = true;
            logf("%s: another mod holds the game's strength level (Kerosene's Lock Current Strength?): left to it, muscle stages not counted", whoName(w));
            notifyf("%s's strength level is held by another mod (Kerosene: Training Levels > Lock Current Strength). Turn it off to use Heavy Weight's muscle levels", whoName(w));
        }
    };
    const int top = topOpen(w, muscle) - 4;
    auto put = [&](int level, int fatTo, int ring) {
        const int to = level * 4 + fatTo;
        g_musPutAt[w] = g_now;
        if (level != muscle) g_healthUndo[w] = g_now + 1.5;
        const bool ok = recPut(S + 4, uint32_t(to)) && recPut(S + 8, uint32_t(fatTo)) && recPut(S + 20, uint32_t(level)) && recPut(S + 28, uint32_t(ring));
        m.muscle = level, m.fat = fatTo, m.id = to, m.steps = ring, m.at = g_now;
        return ok;
    };
    auto tell = [&](const char* how, int from) {
        g_dirty = true, g_skinAt = 0;
        logf("%s: muscles %s: stage %d -> %d (game: level %d, ring %d)", whoName(w), how, from + 4, st.mus + 4, m.muscle, m.steps);
    };
    const int from = st.mus;
    if (noBody) {
        if (bounced) { leave(); return; }
        const bool last = st.mus >= top;
        if (!last) ++st.mus;
        put(3, fat, last ? 3 : 0);
        tell(last ? "stay at the last stage" : "gained with fat", from);
        return;
    }
    if (!moved) {
        if (was.steps < 3 && steps >= 3 && muscle >= 3) {  // a full ring at the top
            const int base = muscle > 3 ? std::max(1, st.mus) : st.mus;
            if (base >= top) return;  // the last one: the ring stays as the game has it
            st.mus = base + 1;
            recPut(S + 28, 0), m.steps = 0;
            skinPending(S, true);
            tell("gained", from);
        } else if (muscle > 3 && g_now - m.at > 20.0) {  // Enhanced in free play: as a stage of ours, so that fat can come
            if (storyEnhanced(w)) { m.at = g_now - 18.0; return; }
            st.mus = std::max(1, st.mus);
            put(3, 0, std::min(2, steps));
            tell("told from Enhanced", from);
        }
        return;
    }
    if (was.muscle <= 3 && muscle > 3 && storyEnhanced(w)) {  // the montage's end
        m.before = w == LUCIA && g_mont.on && g_mont.musBefore >= 0 ? g_mont.musBefore : st.mus;
        const int start = g_montFrom[w] > 0 ? g_montFrom[w] : (was.muscle == 3 ? 4 + st.mus : was.muscle + 1);  // (not known: as now)
        const int to = start <= 1 ? 5 : std::min(topStage(w), start + 3);
        st.mus = to > 5 ? to - 4 : 0;
        if (st.mus != from) tell("by the mission", from);
        logf("%s: the montage: level %d before the mission%s -> level %d", whoName(w), start, g_montFrom[w] > 0 ? "" : " (not seen: the level before Enhanced)", to);
        return;
    }
    if (was.muscle == 3 && muscle > 3) {
        if (bounced) { leave(); return; }
        const bool last = st.mus >= top;
        if (!last) ++st.mus;
        put(3, 0, last ? 3 : 0);
        tell(last ? "stay at the last stage" : "gained", from);
    } else if (was.muscle == 3 && muscle < 3 && st.mus > 0 && !storyHolds(w)) {
        const int lost = 3 - muscle, ours = std::min(st.mus, lost);  // (more than one after a long time)
        st.mus -= ours;
        put(muscle + ours, fat, std::min(2, steps));
        skinPending(S, true);
        tell("lost", from);
    } else if (was.muscle > 3 && muscle < 3 && m.before >= 0) {  // the mission begun again
        st.mus = m.before, m.before = -1;
        tell("back to before the mission", from);
    } else if (muscle > 3 && storyEnhanced(w)) {
        m.before = st.mus;
    }
}
// ---- Lucia's buffed phase (after Making Gainz) ----
// The story keeps her at Enhanced, and bit 1 of her object's field 80 stops every change of weight and loss of muscles; the food still
// counts. As it is she stays at Low 4 there: stages below Low end with it. With "Unlock Weight Gain After Making Gainz" the mod takes the
// bit out and tells Enhanced as a stage of ours at the game's Max, where fat can come and go. Switched off, both are put back.
// The phase ends in a mission: the script sets body id 12 outright (nothing happens at 12; with fat she would drop to Low: undone) and
// takes the bit out. The fifth level is opened to the workouts after it. State::phase goes with the save.
constexpr uint32_t kPhaseEnd = 0x974213CC;  // that mission's script
constexpr double kPhaseCalm = 5.0;          // so long without a scene, a load or another record
int g_endTest = -1;                         // the offline tests' answer
bool inPhaseEnd() { return g_endTest >= 0 ? g_endTest != 0 : scriptAt(kPhaseEnd) != 0; }
struct PhaseSeen { uintptr_t S = 0; int fat = 0, extra = 0; double calm = 0; } g_phase;
double g_phaseAt = 0;
// The game doesn't dress her anew while the lock is on (method 20 asks for it). So when she is back at Enhanced and still wears another level's
// body kit, the lock waits, or is taken out for the moment, until she has the story's (which of its two is the player's choice in the montage).
double g_lentAt = -1;     // since when the lock is out for that
bool g_lentVain = false;  // it didn't help: not again
constexpr double kLentMost = 120.0;
int g_wornTest = -1;      // the offline tests' answer
int phaseKit() {  // the look she wears: 1 Enhanced, 0 another, -1 not known (Jason is played)
    if (g_wornTest >= 0) return g_wornTest;
    const Kit* const k = g_pedWho == LUCIA && g_main.ped ? wornKit(LUCIA, g_main.ped) : nullptr;
    return !k ? -1 : k->map == M_ENHANCED || k->map == M_STEROIDS;
}
void phaseForget() { g_phase = PhaseSeen{}, g_lentAt = -1, g_lentVain = false; }
bool phasePut(int level, uint32_t steps) {  // Enhanced or the game's Max, at fat Low
    const uintptr_t S = g_rec[LUCIA].S;
    State& st = g_st[LUCIA];
    const bool ok = recPut(S + 4, level > 3 ? 16u : 12u) && recPut(S + 8, 0) && recPut(S + 20, uint32_t(level)) && recPut(S + 28, std::min(2u, steps));
    storyForget(), muscleForget(), calForget();
    st.muscle = level, st.vanilla = 0, g_dirty = true;
    g_musPutAt[LUCIA] = g_now, g_healthUndo[LUCIA] = g_now + 1.5;
    g_pendOurs[LUCIA] = skinPending(S, true) == 1, g_skinAt = 0;
    return ok;
}
void phaseTick() {
    uint32_t f[8] = {};
    if (!g_enabled || g_candidate >= 0 || !g_burst.empty() || !recOk(LUCIA, f) || !recRead(g_rec[LUCIA].S, f, 8, nullptr)) { phaseForget(); return; }
    if (f[3] != 0) return;
    const uintptr_t S = g_rec[LUCIA].S, ob = g_rec[LUCIA].object;
    State& st = g_st[LUCIA];
    const bool same = g_phase.S == S;
    if (same && st.phase >= 2 && g_phase.fat > 0 && f[2] == 0 && f[1] == 12 && f[5] == 3 && inPhaseEnd()) {  // the phase's end: her weight stays
        const uint32_t fat = uint32_t(g_phase.fat);
        if (recPut(S + 8, fat) && recPut(S + 4, 12 + fat)) f[2] = fat, f[1] = 12 + fat;
        st.vanilla = int(fat), st.extra = g_phase.extra, g_dirty = true;
        g_pendOurs[LUCIA] = skinPending(S, true) == 1, g_skinAt = 0;
        storyForget();  // not the montage
        logf("Lucia: the story set her to fat Low at the end of the buffed phase: back to %s", kStageName[std::max(0, stageOf(LUCIA))]);
    }
    g_phase = {S, int(f[2]), st.extra, same ? g_phase.calm : g_now};
    if (g_now < g_phaseAt && g_phaseAt - g_now <= 1.0) return;
    g_phaseAt = g_now + 0.5;
    const bool scene = g_cutscene || inGym();
    if (scene) g_phase.calm = g_now;
    if (g_lentAt < 0 && g_now - g_phase.calm < kPhaseCalm) return;
    uint32_t hash = 0;
    int32_t lock = 0;
    if (!ob || !rd(ob, hash) || hash != kLuciaHash || !rd(ob + 76, lock)) return;
    auto become = [&](int phase) {
        if (st.phase == phase) return;
        logf("Lucia: buffed phase: %d -> %d", st.phase, phase);
        st.phase = phase, g_dirty = true;
    };
    if (g_lentAt >= 0) {
        const int kit = phaseKit();
        const bool late = g_now - g_lentAt > kLentMost;
        if (!scene && !late && kit != 1 && !g_unlock && f[1] == 16) return;
        if (!g_unlock && f[1] == 16) recPut(ob + 76, uint32_t(lock | 1));
        logf("Lucia: buffed phase: %s, the story's lock back", kit == 1 ? "she wears the story's body" : scene ? "a scene" : late ? "not dressed anew" : "changed meanwhile");
        g_lentAt = -1, g_lentVain = late && kit == 0;
        return;
    }
    if (fifthOpen()) return become(st.phase && inPhaseEnd() ? 3 : 0);  // (that mission sets her to Low again after it)
    const bool locked = lock > 0 && lock < 100 && (lock & 1), enhanced = f[1] == 16 && f[5] > 3, end = inPhaseEnd();
    if (enhanced && locked && !end && (st.phase == 0 || st.phase == 3)) become(1);
    if (!st.phase) return;
    if (end) become(3);
    if (g_unlock) {
        if (locked && recPut(ob + 76, uint32_t(lock & ~1))) logf("Lucia: the story's weight lock taken out (%d -> %d)", lock, lock & ~1);
        if (enhanced && !end && g_now >= g_musLeaveUntil[LUCIA]) {
            st.mus = std::max(1, st.mus);
            const bool ok = phasePut(3, f[7]);
            logf("Lucia: buffed phase unlocked: Enhanced told as level %d at the game's Max%s", st.mus + 4, ok ? "" : " (failed)");
            notifyf("Lucia can gain and lose weight now");
        }
        if (st.phase == 1) become(2);
    } else if (st.phase == 2) {
        if (st.mus == 1) st.mus = 0;
        st.extra = 0;
        const bool ok = phasePut(4, f[7]);  // the lock follows once she is dressed for it
        logf("Lucia: buffed phase locked again: Enhanced, fat Low%s", ok ? "" : " (failed)");
        notifyf("Lucia is back to the story's body: Fat Low 4");
        become(1);
        phaseForget();
        g_lentAt = g_now;
    } else if (enhanced && !end && phaseKit() == 0 && !g_lentVain) {
        logf("Lucia: buffed phase: Enhanced in another level's skin: dressed anew");
        if (locked) recPut(ob + 76, uint32_t(lock & ~1));
        g_pendOurs[LUCIA] = skinPending(S, true) == 1, g_skinAt = 0;
        g_lentAt = g_now;
    } else if (enhanced && !end && !locked) {  // left out by a save made in between
        recPut(ob + 76, uint32_t(lock | 1));
    }
    if (!g_unlock && st.phase == 1 && enhanced && st.extra < 0) {
        logf("Lucia: the story keeps her at Low 4 in the buffed phase (was %s)", kStageName[std::max(0, stageOf(LUCIA))]);
        st.extra = 0, g_dirty = true;
    }
}
// The game's strength number: 100 for Jason at his Max and for Lucia only at Enhanced (90 at Max). Hers is 100 from stage 5 on.
extern std::atomic<int> g_levelNow, g_levelTop, g_levelGame;
void levelTick(int who) {  // for the texts
    uint32_t f[6];
    if (!g_enabled || !g_muscleOn || who < 0 || !recOk(who, f)) { g_levelNow = 0; return; }
    const int top = topOpen(who, int(f[5]));
    g_levelTop = top, g_levelGame = int(f[5]) + 1;
    g_levelNow = f[5] >= 3 && g_st[who].mus > 0 ? std::min(top, g_st[who].mus + 4) : std::min(5, int(f[5]) + 1);
}
// The game adds to a character's health with a level it gives and takes it back with one lost. When such a step is undone here, so is that.
double g_healthUndo[2] = {-1, -1};
void healthTick() {
    static int most[2] = {};
    static constexpr int kIds[2] = {629037996, 803581780};
    for (int w = 0; w < 2; ++w) {
        if (!g_rec[w].S) { most[w] = 0; continue; }
        const int now = vh::invoke<int>(0x5BEA2E0B99571F5Aull, int(kIds[w]), 30);
        if (g_now >= g_healthUndo[w] || most[w] <= 0 || now == most[w]) { if (g_now >= g_healthUndo[w]) most[w] = now; continue; }
        const int health = vh::invoke<int>(0x5BEA2E0B99571F5Aull, int(kIds[w]), 0);
        vh::invoke<int>(0xC9441974E6FA0BD7ull, int(kIds[w]), 30, most[w]);
        vh::invoke<int>(0xC9441974E6FA0BD7ull, int(kIds[w]), 0, std::max(1, std::min(most[w], health + most[w] - now)));
        logf("%s: health %d put back to %d (the game's step was undone)", whoName(w), now, most[w]);
    }
}
// Lucia's max health with levels of ours (the body dressed for them): 100, as the game's own fifth level gives her. The game takes
// nothing above 100 (0.36.0 tried +5 a level: seen in game, the bar stays). The game's own value is kept (State::health) and put back when they are gone.
int healthWanted(int w) { return w == LUCIA && g_enabled && realOurs(w) > 0 ? 100 : 0; }  // Jason's is the game's: 100 at his Max
void strengthTick(int) {
    static double at = 0;
    static int said = 0;
    if (g_now < at) return;
    at = g_now + 1.0;
    static constexpr int kIds[2] = {629037996, 803581780};
    // Health goes by stats of its own (0 now, 30 at most), which the game raises with the strength (29): Lucia 90 at Max, 100 at Enhanced.
    constexpr int kStrength = 29, kHealth = 0, kHealthMost = 30;
    for (int w = 0; w < 2; ++w) {
        if (!g_rec[w].S || g_dress[w].muscle < 0) continue;
        auto get = [&](int stat) { return vh::invoke<int>(0x5BEA2E0B99571F5Aull, kIds[w], stat); };
        auto put = [&](int stat, int v) { vh::invoke<int>(0xC9441974E6FA0BD7ull, kIds[w], stat, v); };
        const int want = healthWanted(w);
        if (!want && g_st[w].mus > 0 && g_enabled) continue;  // gained, not dressed for it yet
        int& had = g_st[w].health;
        const int now = get(kStrength), most = get(kHealthMost), health = get(kHealth);
        // Lucia's strength number: 100 from level 5 on, as the game's Enhanced has it
        const int strong = w == LUCIA ? (want ? 100 : 90) : now;
        const bool strength = w == LUCIA && now != strong && (now == 90 || now == 100 || (now == 80 && g_st[w].muscle == 3));
        const bool up = want && most >= 50 && most != want, down = !want && had > 0;
        if (!strength && !up && !down) continue;
        if (strength) put(kStrength, strong);
        if (up) {
            if (had == 0) had = std::min(most, w == LUCIA && g_dress[w].muscle == 3 ? 90 : 100);  // the game's own for the level (or less, set by hand)
            g_dirty = true, put(kHealthMost, want), put(kHealth, std::max(1, std::min(want, health + want - most)));
        }
        if (down) {
            if (most > had) put(kHealthMost, had), put(kHealth, std::max(1, std::min(had, health - (most - had))));
            had = 0, g_dirty = true;
        }
        if (said++ < 30) logf("%s: strength %d -> %d, health %d of %d -> %d of %d", whoName(w), now, get(kStrength), health, most, get(kHealth), get(kHealthMost));
    }
}
// ---- a pending change of body without the wardrobe ----
// The fitness script (name hash 17CA1D94) looks after each character every 20 minutes of the game's time through method 18 of the
// character's class; method 20, of the same form (the object only, nothing back), is what the wardrobe and a sleep call. While a change is
// pending, method 18 points to it; the one call left out counts the time passed at its next turn. (1.0.2.1: classes 2973 and 4469,
// 0x88 bytes each, +58 the methods, 8 bytes each.)
constexpr uint32_t kFitnessScript = 0x17CA1D94;
extern const uint32_t kEatScript = kFitnessScript;
struct Method { int cls; uint32_t look, dress; };
constexpr Method kMethods[2] = {{2973, 0x255C96, 0x2576D3}, {4469, 0x263EC7, 0x265904}};
uintptr_t g_methods[2] = {};  // where method 18 is, while it points elsewhere
uintptr_t scriptAt(uint32_t name) {
    uintptr_t buckets = 0, entries = 0, slots = 0, at = 0;
    uint32_t nb = 0, size = 0;
    if (!rd(g_base + 0x9DD7C58, buckets) || !rd(g_base + 0x9DD7C60, nb) || !rd(g_base + 0x9DD7C48, entries) || !rd(g_base + 0x9DD7C00, slots) || !rd(g_base + 0x9DD7C08, size) || nb == 0 || nb > 1u << 20 || size != 0x38) return 0;
    for (uint32_t b = 0; b < nb; ++b) {
        uint32_t i = 0xFFFFFFFFu, e[3] = {};
        if (!rd(buckets + uint64_t(b) * 4, i)) return 0;
        for (int n = 0; i < 1000000 && n < 100; ++n, i = e[2]) {
            if (!rd(entries + uint64_t(i) * 12, e)) return 0;
            if (e[0] != name) continue;
            uint32_t h = 0;
            return rd(slots + uint64_t(e[1] & 0x3FFFFF) * size, at) && at && rd(at + 0x10, h) && h == name ? at : 0;
        }
    }
    return 0;
}
void quickOff() {  // plain memory, from any thread
    for (int i = 0; i < 2; ++i) {
        uint64_t now = 0;
        if (g_methods[i] && rd(g_methods[i], now) && now == kMethods[i].dress) recPut(g_methods[i], kMethods[i].look);
        g_methods[i] = 0;
    }
}
extern bool g_cutscene;
void quickTick() {
    static double lookAt = 0;
    bool waits = false;
    uint32_t f[6];
    if (!g_cutscene)
        for (int w = 0; w < 2; ++w) waits = waits || (g_pendOurs[w] && g_rec[w].S && recOk(w, f) && skinPending(g_rec[w].S, false) == 1);
    if (!waits) {
        if (g_methods[0] || g_methods[1]) quickOff();
        return;
    }
    if (g_methods[0] || g_now < lookAt) return;
    lookAt = g_now + 0.2;
    static bool said = false;
    const uintptr_t at = scriptAt(kFitnessScript);
    uintptr_t classes = 0, to[2] = {};
    bool ok = at && rd(at + 0x30, classes) && classes;
    for (int i = 0; ok && i < 2; ++i) {
        uintptr_t m = 0;
        uint64_t look = 0, dress = 0;
        ok = rd(classes + uint64_t(kMethods[i].cls) * 0x88 + 0x58, m) && m && rd(m + 18 * 8, look) && rd(m + 20 * 8, dress) && look == kMethods[i].look && dress == kMethods[i].dress;
        to[i] = m + 18 * 8;
    }
    if (!ok) {
        if (!said) said = true, logf("body: the fitness script isn't as known: changes wait for the wardrobe");
        return;
    }
    for (int i = 0; i < 2; ++i)
        if (recPut(to[i], kMethods[i].dress)) g_methods[i] = to[i];
}
// ---- the gym's weights: 11 for Lucia, 10 for Jason, one opened by each muscle level ----
// Changes in the loaded gym script (000476, 1.0.2.1; +E8 its code): the menu's rows, up and down, the numbers (lbs and kg), which are open,
// "(CURRENT)", the bars, plates, pins and dumbbells, how hard the chosen one is (by the level: at it the game's hardest) and the step the
// workout is reported as (a lighter one fills the ring less). A mission with its own word on the weight: all as the game has it.
#include "gym_weights.inc"
constexpr uint32_t kGymScript = 0x9EDAAB12;
constexpr int kGymN = int(sizeof kGymPatches / sizeof *kGymPatches);
std::vector<uint8_t> g_gymOurs[kGymN], g_gymTheirs[kGymN];  // made up from the loaded script; what stood there
uint64_t fnv1a(const uint8_t* b, size_t n, uint64_t h) {
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}
bool gymPut(uintptr_t a, const uint8_t* b, size_t n) {
    __try {
        memcpy(reinterpret_cast<void*>(a), b, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Our side of every place, with what is taken from the game's code; false: this isn't the script as known (and nothing was changed).
bool gymMake(uintptr_t code, uint32_t& bad) {
    std::vector<uint8_t> theirs[kGymN], ours[kGymN];
    for (int i = 0; i < kGymN; ++i) {
        const GymPatch& p = kGymPatches[i];
        theirs[i].resize(p.size), bad = p.at;
        if (!peek(code + p.at, theirs[i].data(), p.size) || fnv1a(theirs[i].data(), p.size) != p.theirs) return false;
        ours[i].assign(p.ours, p.ours + p.size);
    }
    uint64_t h = fnv1a(nullptr, 0);
    for (const GymTake& t : kGymTake) {
        bad = t.from;
        if (t.patch >= kGymN || size_t(t.to) + t.size > ours[t.patch].size() || !peek(code + t.from, ours[t.patch].data() + t.to, t.size)) return false;
        h = fnv1a(ours[t.patch].data() + t.to, t.size, h);
    }
    if (h != kGymTakeHash) return false;
    for (int i = 0; i < kGymN; ++i) g_gymTheirs[i].swap(theirs[i]), g_gymOurs[i].swap(ours[i]);
    return true;
}
// 1: ours stand everywhere, 0: the game's do, -1: neither (some of each, or another script).
int gymState(uintptr_t code) {
    static std::vector<uint8_t> now;
    int ours = 0, theirs = 0;
    for (int i = 0; i < kGymN; ++i) {
        const GymPatch& p = kGymPatches[i];
        now.resize(p.size);
        if (!peek(code + p.at, now.data(), p.size)) return -1;
        if (fnv1a(now.data(), p.size) == p.theirs) { ++theirs; continue; }
        if (g_gymOurs[i].size() != p.size) return -1;
        if (!i) for (uint32_t k : kGymLevelAt) now[k] = g_gymOurs[0][k];
        ours += now == g_gymOurs[i];
    }
    return ours == kGymN ? 1 : theirs == kGymN ? 0 : -1;
}
bool gymWrite(uintptr_t code, bool on) {  // the new code first, what leads to it after; back the other way
    for (int k = 0; k < kGymN; ++k) {
        const int i = on ? k : kGymN - 1 - k;
        const auto& b = on ? g_gymOurs[i] : g_gymTheirs[i];
        if (b.size() != kGymPatches[i].size || !gymPut(code + kGymPatches[i].at, b.data(), b.size())) return false;
    }
    return true;
}
void gymLevels(uintptr_t code, const int level[2]) {  // Lucia's, Jason's; stored as the script's operands are
    for (int i = 0; i < 2; ++i) {
        const uint8_t v = uint8_t((level[i] * 0x65) ^ 0x85);
        uint8_t is = v;
        const uintptr_t at = code + kGymPatches[0].at + kGymLevelAt[i];
        if (peek(at, &is, 1) && is != v) gymPut(at, &v, 1);
    }
}
void gymSet(bool on) {  // plain memory, from any thread; all as known or nothing
    static bool said = false;
    const uintptr_t at = scriptAt(kGymScript);
    uintptr_t code = 0;
    if (!at || !rd(at + 0xE8, code) || !code) return;
    const int is = gymState(code);
    if (!on) {
        if (is != 0 && !g_gymTheirs[0].empty()) gymWrite(code, false);
        return;
    }
    const int level[2] = {muscleLevel(LUCIA), muscleLevel(JASON)};
    if (is != 1) {
        uint32_t bad = 0;
        if (said) return;
        if (is != 0 || !gymMake(code, bad)) {
            said = true, logf("gym weights: the game's script isn't as known (%X): left alone", bad); notifyf("Heavy Weight: the gym's weights couldn't be added (ViceHook.log)");
            return;
        }
        if (!gymWrite(code, true)) {
            said = true, gymWrite(code, false), logf("gym weights: couldn't be put in: left alone");
            return;
        }
        logf("gym weights: in (Lucia level %d, Jason level %d)", level[0], level[1]);
    }
    gymLevels(code, level);
}
void gymTick() {
    static double next = 0;
    if (g_now < next && next - g_now < 1.0) return;
    next = g_now + 0.5;
    gymSet(true);
}
void skinOff() {  // the rows the game's own again: plain memory, from any thread
    gymSet(false);
    eatSet(false);
    quickOff();
    if (g_gameState > 0) for (int w : {JASON, LUCIA}) skinPut(w, skinRows(w), -1, 0);
}

// The scans go in pieces: a memory region can be gigabytes, and an unload has to wait for this thread (a scan that only
// looked at g_findStop between regions outlived the 10 s wait, and the module was unloaded under it).
constexpr size_t kPiece = 8u << 20;
// A character object's record: into out if it is one (of two, the one with the later time).
void takeObject(uintptr_t at, FindOut& out) {
    uint32_t hash = 0;
    if (!peek(at, &hash, 4)) return;
    const int w = hash == kJasonHash ? JASON : LUCIA;
    ++out.objects;
    uint32_t f[14] = {};
    for (int off : {68, 76}) {  // 76: the older layout looked for, never seen since
        uint64_t p = 0, header = 0;
        if (!peek(at + off, &p, 8) || p < 0x10000 || p > 0x7FFFFFFFFFFFull || (p & 3)) continue;
        const uintptr_t S = uintptr_t(p) + 8;
        if (!recRead(S, f, 14, &header) || f[0] != hash) continue;
        if (f[1] > 20 || f[2] > 3 || f[5] > 4 || !(f[3] == 0 || f[3] == 1 || f[3] == 0xFFFFFFFFu)) {  // as recOk()
            ++out.bad, out.badAt = S;
            memcpy(out.badF, f, sizeof out.badF);
            return;
        }
        if (!out.S[w] || f[13] >= out.time[w]) out.S[w] = S, out.header[w] = header, out.object[w] = at, out.time[w] = f[13];
        return;
    }
}
// [lo, hi). slow: memory that isn't cached too (reading it takes far longer; some graphics memory is such).
void findIn(uintptr_t lo, uintptr_t hi, bool slow, FindOut& out) {
    constexpr size_t kPage = 0x1000, kPages = kPiece / kPage;
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> ws;
    uintptr_t a = lo;
    MEMORY_BASIC_INFORMATION mi{};
    auto look = [&](uintptr_t from, uintptr_t to, uintptr_t end) {
        uintptr_t at[64];
        out.bytes += to - from;
        const size_t got = scanPairs(reinterpret_cast<const uint32_t*>(from), (std::min(to + 8, end) - from) / 4, at, 64);  // + 8: a pair across two pieces
        for (size_t i = 0; i < got; ++i) takeObject(at[i], out);
    };
    while (!g_findStop && a < hi && VirtualQuery(reinterpret_cast<void*>(a), &mi, sizeof mi)) {
        const uintptr_t end = uintptr_t(mi.BaseAddress) + mi.RegionSize, from = std::max(uintptr_t(mi.BaseAddress), lo), to = std::min(end, hi);
        const bool rw = mi.State == MEM_COMMIT && (mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
                        !(mi.Protect & PAGE_GUARD);
        if (rw && !slow && (mi.Protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE))) out.skipped += to - from;
        else if (rw)
            for (uintptr_t p = from; p < to && !g_findStop; p += kPiece) {
                const uintptr_t pe = std::min(p + kPiece, to);
                if (mi.Type == MEM_PRIVATE) { look(p, pe, to); continue; }
                // Shared memory: only the pages that are in use. Reading one that never was makes the system fill it, and the
                // layer holds two blocks of 16 GB: a search through them took the process from 15 to 47 GB.
                const size_t n = std::min(kPages, size_t((pe - p + kPage - 1) / kPage));
                ws.assign(n, {});
                for (size_t i = 0; i < n; ++i) ws[i].VirtualAddress = reinterpret_cast<void*>(p + i * kPage);
                if (!K32QueryWorkingSetEx(GetCurrentProcess(), ws.data(), DWORD(n * sizeof ws[0]))) { out.skipped += pe - p; continue; }
                for (size_t i = 0; i < n;) {
                    size_t j = i;
                    const bool in = ws[i].VirtualAttributes.Valid;
                    while (j < n && bool(ws[j].VirtualAttributes.Valid) == in) ++j;
                    // (no look past the last page in use: the next one may never have been)
                    if (in) look(p + i * kPage, std::min(p + j * kPage, pe), j < n ? p + j * kPage : pe);
                    i = j;
                }
            }
        if (end <= a) break;
        a = end;
    }
}
DWORD findWork() {
    const DWORD t0 = GetTickCount();
    const int who = g_findWho;
    const uintptr_t hint = g_findHint & ~uintptr_t(0xFFFF);
    FindOut out{};
    auto done = [&] { return g_findStop || (who >= 0 && out.S[who]); };
    if (rd(g_base + kScriptHeap, out.heap) && out.heap > kHeapBack + 0x10000 && out.heap < 0x7FFFFFFFFFFFull)
        findIn((out.heap & ~uintptr_t(0xFFFF)) - kHeapBack, out.heap + kHeapOn, true, out), out.where = 1;
    if (!done() && g_findFull && hint > kNear) findIn(hint - kNear, hint + kNear, false, out), out.where = 2;
    if (!done() && g_findFull) {
        const uintptr_t heap = out.heap;
        out = FindOut{};
        out.heap = heap;
        findIn(0x10000, 0x7FFFFFFF0000ull, false, out), out.where = 3;
    }
    out.ms = GetTickCount() - t0;
    if (!g_findStop) {
        g_findOut = out;
        InterlockedExchange(&g_findDone, 1);
    }
    InterlockedExchange(&g_findBusy, 0);
    return 0;
}
// The thread begins in a few bytes of their own page (never freed), not in this module: an unload can come between its
// making and its first instruction, and it can't be waited for then (it waits for the loader's lock, which the unload
// holds) nor be killed (it may hold locks of the system's own: a process hung on that in a test). state: 1 made, 2 running
// our code, 0 out of it, 3 called off before it began. The bytes: if state goes 1 -> 2, call fn.
struct Launch { volatile LONG state; LONG pad; void* fn; uint8_t code[48]; };
Launch* g_launch = nullptr;
void __fastcall findRun(void*) {
    Launch* l = g_launch;
    findWork();
    InterlockedExchange(&l->state, 0);
}
bool findRunning() { return g_launch && (g_launch->state == 1 || g_launch->state == 2); }
__declspec(noinline) void findLaunch() {
    if (!g_launch) {
        auto* l = static_cast<Launch*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!l) return;
        l->fn = reinterpret_cast<void*>(&findRun);
        // sub rsp,28h; mov r10,l; mov eax,1; mov edx,2; lock cmpxchg [r10],edx; jne out; xor ecx,ecx; call [r10+8];
        // out: xor eax,eax; add rsp,28h; ret
        const uint8_t a[] = {0x48, 0x83, 0xEC, 0x28, 0x49, 0xBA}, b[] = {0xB8, 1, 0, 0, 0, 0xBA, 2, 0, 0, 0, 0xF0, 0x41, 0x0F, 0xB1, 0x12, 0x75, 0x06, 0x31, 0xC9,
                             0x41, 0xFF, 0x52, 0x08, 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x28, 0xC3};
        memcpy(l->code, a, sizeof a), memcpy(l->code + sizeof a, &l, 8), memcpy(l->code + sizeof a + 8, b, sizeof b);
        FlushInstructionCache(GetCurrentProcess(), l, sizeof *l);
        g_launch = l;
    }
    InterlockedExchange(&g_findBusy, 1);
    InterlockedExchange(&g_launch->state, 1);
    g_findThread = CreateThread(nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<uintptr_t>(g_launch->code)), nullptr, 0, nullptr);
    if (!g_findThread) InterlockedExchange(&g_launch->state, 0), InterlockedExchange(&g_findBusy, 0);
}
void liveInvalidate(double delay) {
    g_rec[0].S = g_rec[1].S = 0;
    g_findFails = 0;
    g_findAt = g_now + delay;
    g_fullAt = g_findAt + 10.0;  // the heap alone for a while: the script may not have made its objects yet
}
void liveStartFind() {
    if (g_findBusy || findRunning()) return;
    g_findFull = g_now >= g_fullAt;
    if (g_findThread) CloseHandle(g_findThread), g_findThread = nullptr;
    findLaunch();
}
void liveStopFind() {
    InterlockedExchange(&g_findStop, 1);
    if (g_launch) {
        if (InterlockedCompareExchange(&g_launch->state, 3, 1) == 1) g_launch = nullptr;  // it hasn't begun and won't: the page is left to it
        for (int i = 0; g_launch && i < 5000 && g_launch->state == 2; ++i) Sleep(1);
        if (g_launch && g_launch->state == 2) pinModule("the record search didn't stop");
        Sleep(20);  // its last instructions here
    }
    if (g_findThread) CloseHandle(g_findThread), g_findThread = nullptr;
    g_findBusy = g_findDone = 0;
    InterlockedExchange(&g_findStop, 0);  // switched on again, it looks again
}

// The nightly report (the script's thread, inside its update): value = the level the script just set (S+8 after
// S+8 += S+12). Returns the level to report; the script reads S+8 again for the body, so a level put back holds.
struct HoldEv { int who, delta, from, to; };
HoldEv g_holdRing[16];
volatile LONG g_holdHead = 0;
LONG g_holdTail = 0;
int32_t holdReport(uint32_t ch, int32_t value) {
    if (!g_enabled) return value;
    const int w = ownerWho(ch);
    if (w < 0) return value;
    uint32_t f[6];
    if (!recOk(w, f) || int32_t(f[2]) != value) return value;
    const int pend = int32_t(f[3]);
    if (pend != 1 && pend != -1) return value;  // not the nightly step (a load, a menu): as it is
    const int prev = value - pend, extra = g_st[w].extra;
    HoldEv e{w, 0, prev, value};
    bool hold = false;
    if (pend == -1 && extra > 0) {
        hold = true;  // a loss takes an added stage first
        e.delta = -1;
    }
    if (pend == 1 && prev == 0 && extra < 0) hold = true, e.delta = 1;  // below Low: a gain gives one of those back first
    if (hold) {
        if (!recPut(g_rec[w].S + 8, uint32_t(prev))) return value;
        e.to = prev;
        value = prev;
    }
    if (hold) {
        const LONG at = InterlockedIncrement(&g_holdHead) - 1;
        if (at - g_holdTail < 16) g_holdRing[uint32_t(at) % 16] = e;
    }
    return value;
}

// ---- Lucia's training montage (script 000432) ----
// The mission sets her body type by day: fat to Low in the montage's first scene (from Max by way of Medium), the muscle
// level by level to Max, Enhanced (id 16, Low fat only) in its last. Recorded twice, steroids taken and declined
// (research/steroids): 16 scenes follow the first, each in other clothes, put on at the very cut; the waits between are the
// player's exercises. So the clothes are the clock: her stage is kept as the game takes her fat, then goes down in four
// equal parts (kTurns), whatever stage and muscle she began with, and is Low with Enhanced.
// Below Low the same way up: the stages below end evenly, Low 4 with Enhanced. The game has no fat to take then, and with muscles at Medium
// or more nothing in her record tells the first scene. It is the first with other clothes at the very start of a cutscene (those of the mission's
// opening come well into theirs): taken from that (guess), and undone if no montage follows.
// Nights don't come here: with stages added, holdReport() keeps the level.
struct Seen { uintptr_t S = 0; int level = 0, muscle = 0, id = 0; double changed = 0; };
struct Story { bool on = false; int level = 0, muscle = 0, extra = 0, total = 0, scenes = 0, now = 0; double at = 0, done = -1e9; bool guess = false; };
Seen g_seen;
Story g_story;
bool g_cutscene = false;      // one is playing
double g_cutAt = -1e9;        // since when
double g_outfitAt = -1e9;     // when her clothes last changed
Seen g_rise;                  // what she was before a muscle step in a cutscene, at .changed: with other clothes within a second, the montage
constexpr int kScenes = 16, kEnhancedId = 16;
// Her fat changes at four of the scenes, chosen from a video of it: by where the game's muscle steps show (it takes them just after scene 0,
// between 3 and 4, at 8 and 16). Our muscle levels come at the last three (muscleTick).
// With fewer levels than that to go, the later ones are used: the last change is always at the end.
constexpr int kTurns[4] = {1, 4, 8, kScenes};
constexpr double kSceneGap = 0.5, kGuessIdle = 600.0, kStoryIdle = 1800.0, kStoryUndo = 900.0;
void storyForget() { g_seen = g_rise = Seen{}, g_story = Story{}, g_mont = Mont{}; }
void montBegin(const char* why) {
    State& st = g_st[LUCIA];
    if (g_mont.musBefore >= 0 && g_now - g_mont.done < kStoryUndo && st.mus != g_mont.musBefore) {  // the mission begun again
        logf("Lucia: the montage again: muscle stage %d -> %d, as before it", st.mus + 4, g_mont.musBefore + 4);
        st.mus = g_mont.musBefore, g_dirty = true, g_skinAt = 0;
    }
    const int before = g_mont.musBefore >= 0 && g_now - g_mont.done < kStoryUndo ? g_mont.musBefore : st.mus;
    g_mont = Mont{true, 0, before, g_now, -1e9};
    logf("Lucia: the montage begins (%s): level %d before it", why, g_montFrom[LUCIA]);
}
// Only in the mission (its script): a sleep is a scene too, and the fat falls in one now and then.
void montEnd() { if (g_mont.on) g_mont.on = false, g_mont.done = g_now; }
// The stage after the scenes so far, told on top of the game's own level.
void storySet(State& st, int level, const char* why) {
    Story& t = g_story;
    const int left = int(std::count_if(kTurns, kTurns + 4, [&](int k) { return t.scenes < k; }));
    const int stage = (t.total * left + (t.total < 0 ? -3 : 3)) / 4, extra = t.total < 0 ? stage : std::max(0, stage - level);
    if (extra != st.extra) g_dirty = true;
    st.extra = t.now = extra, st.vanilla = level, t.at = g_now;
    logf("Lucia: story weight %s, scene %d of %d (%s): %s", t.total < 0 ? "gain" : "loss", t.scenes, kScenes, why, kStageName[std::max(0, stageOf(LUCIA))]);
    if (t.scenes >= kScenes) t.on = false, t.done = g_now;
}
void storyBegin(State& st, const Seen& was, int level) {
    g_story = Story{true, was.level, was.muscle, st.extra, st.extra < 0 ? st.extra : std::min(kStages - 1, was.level + st.extra), 0, st.extra, g_now, -1e9};
    g_rise = Seen{};
    storySet(st, level, "the montage begins");
}
#include "montage_outfits.inc"
constexpr int kNoScene = -9;
// The scene of the montage an outfit belongs to: 0 to 16, below 0 the mission's opening. One not among them: kNoScene.
int montScene(uint64_t sum) {
    for (int i = 0; sum && i < int(std::size(kMontOutfits)); ++i) if (kMontOutfits[i] == sum) return i - 2;
    return kNoScene;
}
// By her outfits the scene is known for sure, whatever she began with; true: that settles it. The mission's opening, or the first scene once more:
// begun again. Only when an outfit isn't as recorded, the record's steps and the count of outfits go on (storyOutfit).
bool storyScene(int scene) {
    if (!g_enabled || g_candidate >= 0 || !g_seen.S || !inGym()) return false;
    if (scene == kNoScene) return g_mont.on && g_mont.known;  // something between two scenes
    State& st = g_st[LUCIA];
    Story& t = g_story;
    if (scene <= 0 && g_mont.on && (scene < 0 || g_mont.scenes > 0)) {
        logf("Lucia: the montage begun again, by her outfit");
        if (st.mus != g_mont.musBefore) st.mus = g_mont.musBefore, g_dirty = true, g_skinAt = 0;
        if (scene < 0) montEnd();
    }
    if (scene < 0) {
        if (t.on && st.extra == t.now && st.extra != t.extra) st.extra = t.extra, g_dirty = true;
        t = Story{}, g_rise = Seen{};
        return true;
    }
    if (!g_mont.on && scene == 0 && g_seen.muscle < 4) montBegin("its first outfit");
    if (g_mont.on) g_mont.scenes = scene, g_mont.at = g_now, g_mont.known = true, g_mont.guess = false;
    if (t.on && st.extra != t.now) t = Story{};  // changed by hand meanwhile: left alone
    else if (t.on) t.scenes = scene, t.guess = false, storySet(st, g_seen.level, "its outfit");
    else if (scene == 0 && g_seen.muscle < 4) {
        const Seen from = g_rise.S && g_now - g_rise.changed < 1.0 ? g_rise : g_seen;
        if (from.level != 0 || st.extra != 0) storyBegin(st, from, g_seen.level);
    }
    return true;
}
// She wears something else than before (her body's own kit left out).
void storyOutfit(int scene = kNoScene) {
    const bool next = g_now - g_outfitAt > kSceneGap;
    g_outfitAt = g_now;
    if (storyScene(scene)) return;
    const bool first = g_cutscene && g_now - g_cutAt < 1.0 && g_enabled && g_candidate < 0 && g_seen.S && g_seen.level == 0 && g_seen.muscle > 0 && g_seen.muscle < 4 &&
                       (!g_mont.on || !g_story.on) && inGym();
    if (!g_mont.on && g_rise.S && g_now - g_rise.changed < 1.0 && g_enabled && inGym()) montBegin("a muscle step and other clothes");
    else if (!g_mont.on && first) montBegin("other clothes at a scene's start"), g_mont.guess = true;
    else if (g_mont.on && next && g_now - g_mont.at > kSceneGap) ++g_mont.scenes, g_mont.at = g_now;
    Story& t = g_story;
    if (!t.on && g_rise.S && g_now - g_rise.changed < 1.0 && g_enabled && (g_st[LUCIA].extra != 0 || g_rise.level > g_seen.level) && inGym()) {
        storyBegin(g_st[LUCIA], g_rise, g_seen.level);
        return;
    }
    if (!t.on && first && g_mont.scenes == 0 && g_st[LUCIA].extra != 0) {
        storyBegin(g_st[LUCIA], g_seen, 0);
        g_story.guess = true;
        return;
    }
    if (!t.on || !next || g_now - t.at <= kSceneGap || !g_enabled) return;
    State& st = g_st[LUCIA];
    if (st.extra != t.now) { t = Story{}; return; }  // changed by hand meanwhile: left alone
    ++t.scenes;
    storySet(st, g_seen.level, "outfit");
}
// f: her record, just read.
void storyTick(const uint32_t* f) {
    State& st = g_st[LUCIA];
    const int level = int(f[2]), muscle = int(f[5]), id = int(f[1]);
    if (f[3] != 0 || (id != kEnhancedId && id != muscle * 4 + level) || g_candidate >= 0) return;  // being changed, or a load to be decided
    const Seen was = g_seen;
    const uintptr_t S = g_rec[LUCIA].S;
    const bool same = was.S == S, changed = same && (was.level != level || was.muscle != muscle || was.id != id);
    g_seen = {S, level, muscle, id, same && !changed ? was.changed : g_now};
    if (!same || !g_enabled) {
        g_story = Story{}, g_mont = Mont{};
        return;
    }
    Story& t = g_story;
    if (g_mont.on && g_now - g_mont.at > (g_mont.guess ? kGuessIdle : kStoryIdle)) {
        if (g_mont.guess && st.mus != g_mont.musBefore) st.mus = g_mont.musBefore, g_dirty = true, g_skinAt = 0;  // it wasn't the montage
        montEnd();
    }
    if (!changed) {
        if (t.on && g_now - t.at > (t.guess ? kGuessIdle : kStoryIdle)) {
            if (t.guess && st.extra == t.now && st.extra != t.extra) {  // it wasn't the montage
                logf("Lucia: no montage followed: stages below Low %d -> %d", -st.extra, -t.extra);
                st.extra = t.extra, g_dirty = true;
            }
            t = Story{};
        }
        return;
    }
    if (id == kEnhancedId && was.id != kEnhancedId) montEnd();
    else if (g_mont.on && (level > was.level || muscle < was.muscle)) {  // the fat or the muscles back: the mission begun again
        g_mont.on = false, g_mont.done = g_now;
        if (st.mus != g_mont.musBefore) logf("Lucia: the montage begun again: muscle stage %d -> %d", st.mus + 4, g_mont.musBefore + 4), st.mus = g_mont.musBefore, g_dirty = true, g_skinAt = 0;
    }
    else if (!g_mont.on && g_cutscene && inGym() && (level < was.level || (muscle > was.muscle && g_now - g_outfitAt < 1.0))) montBegin(level < was.level ? "the fat drop" : "a muscle step");
    // the mission begun again without a load: back to what she had
    if (level >= was.level && muscle <= was.muscle && level == t.level && muscle == t.muscle && t.total != 0 && (t.on || g_now - t.done < kStoryUndo)) {
        if (st.extra == t.now) {
            logf("Lucia: the story went back to its start: added stages %d -> %d", st.extra, t.extra);
            st.extra = t.extra, g_dirty = true;
        }
        t = Story{};
        return;
    }
    if (t.on && st.extra != t.now) t = Story{};  // changed by hand meanwhile: left alone
    if (muscle > was.muscle) t.guess = g_mont.guess = false;
    if ((st.extra > 0 || (st.extra < 0 && (t.on || inGym()))) && id == kEnhancedId && was.id != kEnhancedId) {
        if (!t.on) t = Story{true, was.level, was.muscle, st.extra, st.extra, 0, st.extra, g_now, -1e9};
        t.scenes = kScenes;
        storySet(st, level, "Enhanced");
    } else if (t.on) {
        if (level != was.level) storySet(st, level, "the game's fat level");  // the same stage, told from the new level
    } else if ((st.extra != 0 || (level < was.level && g_now - g_outfitAt < 1.0)) && inGym() && g_cutscene && (level < was.level || (muscle > was.muscle && g_now - g_outfitAt < 1.0))) {
        storyBegin(st, was, level);
    } else if (g_cutscene && (muscle > was.muscle || level < was.level)) {
        g_rise = was, g_rise.changed = g_now;
    }
}

// Every tick: results of the background scan, the records checked, the level read, old saves at High converted.
void liveTick(int who) {
    while (g_holdTail < g_holdHead) {
        const HoldEv e = g_holdRing[uint32_t(g_holdTail++) % 16];
        State& st = g_st[e.who];
        st.extra += e.delta;
        logf("%s: the game went %s -> %s at night: held at %s, extra %+d -> %d", whoName(e.who), kVanillaName[e.from],
             kVanillaName[e.from + (e.delta >= 0 ? 1 : -1)], kVanillaName[e.to], e.delta, st.extra);
        st.vanilla = e.to;
        g_dirty = true;
    }
    if (g_findDone) {
        InterlockedExchange(&g_findDone, 0);
        const FindOut& o = g_findOut;
        for (int w = 0; w < 2; ++w)
            if (o.S[w]) g_rec[w].S = o.S[w], g_rec[w].header = o.header[w], g_rec[w].object = o.object[w];
        const int w = g_findWho;
        const bool got = w >= 0 && g_rec[w].S;
        static const char* const kWhere[] = {"nowhere", "the script heap", "where it was last time", "all memory"};
        if (got || g_findFull) {
            logf("Game Record: Lucia %s, Jason %s (%zu objects, %.2f s, looked in %s: %.0f MB, %.0f MB left out; heap %llX)", o.S[LUCIA] ? "found" : "not found",
                 o.S[JASON] ? "found" : "not found", o.objects, o.ms / 1000.0, kWhere[o.where], o.bytes / 1048576.0, o.skipped / 1048576.0, (unsigned long long)o.heap);
            if (o.bad)
                logf("Game Record: %zu objects with a record that doesn't look like one, the last at %llX: %08X %u %u %d %08X %u", o.bad, (unsigned long long)o.badAt,
                     o.badF[0], o.badF[1], o.badF[2], int(o.badF[3]), o.badF[4], o.badF[5]);
        }
        if (got) {
            if (g_findHint != g_rec[w].S) g_findHint = g_rec[w].S, g_dirty = true;
            g_findFails = 0;
        } else {  // not there (yet): the heap again soon, everything less and less often
            static const double kAgain[] = {30, 60, 120, 300, 600};
            g_findAt = g_now + 5.0;
            if (g_findFull) g_fullAt = g_now + kAgain[std::min(g_findFails++, 4)];
        }
    }
    if (who < 0) return;
    static double checkAt = 0;
    if (uint32_t f[6]; who == LUCIA && g_seen.S && g_seen.S == g_rec[LUCIA].S && recOk(LUCIA, f) && f[3] == 0 &&
                       (int(f[2]) != g_seen.level || int(f[5]) != g_seen.muscle || int(f[1]) != g_seen.id))
        checkAt = 0;  // set by the story: at once, so the cut doesn't show the game's body first
    if (g_now < checkAt) return;
    checkAt = g_now + 1.0;
    bool missing = false;
    for (int w = 0; w < 2; ++w) {
        uint32_t f[6];
        if (!g_rec[w].S) {
            if (w == LUCIA) storyForget();
            missing = missing || w == who;
            continue;
        }
        if (!recOk(w, f)) {
            logf("%s: fitness record gone (a load?): looking again", whoName(w));
            g_rec[w].S = 0;
            if (w == who) missing = true, g_findFails = 0, g_findAt = std::min(g_findAt, g_now + 4.0), g_fullAt = g_now + 14.0;
            continue;
        }
        State& st = g_st[w];
        const int lv = levelOf(f);
        g_muscleKnown[w] = true;
        if (st.muscle != int(f[5])) {
            logf("%s: muscle level %d (was %d here)", whoName(w), int(f[5]), st.muscle);
            st.muscle = int(f[5]), g_dirty = true;
        }
        if (f[3] != 0 && f[1] < 16 && recPut(g_rec[w].S + 12, 0) && recPut(g_rec[w].S + 8, uint32_t(lv)) && recPut(g_rec[w].S + 4, f[5] * 4 + uint32_t(lv)))
            logf("%s: a step left waiting in the save taken back (level %s)", whoName(w), kVanillaName[lv]), f[3] = 0, f[2] = uint32_t(lv);
        if (st.vanilla != lv) {
            logf("%s: the game's fat level is %s (was %s here)", whoName(w), kVanillaName[lv], st.vanilla < 0 ? "?" : kVanillaName[st.vanilla]);
            st.vanilla = lv;
            g_dirty = true;
        }
        if (w == LUCIA) storyTick(f);
        if (st.extra < 0 && lv > 0 && f[3] == 0 && g_candidate < 0 && g_burst.empty()) {  // set to a higher level elsewhere: those below Low are over
            logf("%s: %d below Low dropped: the game's level is %s", whoName(w), -st.extra, kVanillaName[lv]);
            st.extra = 0, g_dirty = true;
        }
        // Stages on top of High (saves up to 1.1.1 kept the game there): one of them is the game's Max, the same stage. Only once it has been so for a
        // while: not in a scene (the story reads the level then), while a change waits, or while a load may be under way (the stages are another save's then).
        static uintptr_t highS[2] = {};
        static double highAt[2] = {};
        if (!(g_enabled && f[2] == uint32_t(kHigh) && st.extra > 0 && f[3] == 0 && f[5] <= 3 && f[1] == f[5] * 4 + uint32_t(kHigh) && !g_cutscene && !g_story.on && !g_mont.on &&
              g_candidate < 0 && g_burst.empty()))
            highS[w] = 0;
        else if (highS[w] != g_rec[w].S)
            highS[w] = g_rec[w].S, highAt[w] = g_now;
        else if (g_now - highAt[w] >= 2.5 && recPut(g_rec[w].S + 8, uint32_t(kVanillaMax)) && recPut(g_rec[w].S + 4, f[5] * 4 + uint32_t(kVanillaMax))) {
            --st.extra, st.vanilla = kVanillaMax, highS[w] = 0, g_dirty = true;
            logf("%s: High + %d taken as the game's Max + %d (stage %s kept)", whoName(w), st.extra + 1, st.extra, kStageName[stageOf(w)]);
        }
    }
    // One search per load or change of character; the other one's record is found when it is played.
    if (missing && who != g_findWho) g_findFails = 0, g_findAt = std::min(g_findAt, g_now + 4.0), g_fullAt = std::min(g_fullAt, g_now + 14.0);
    if (missing && !g_findBusy && !findRunning() && g_now >= g_findAt) {
        g_findWho = who;
        g_findAt = g_now + 60.0;
        liveStartFind();
    }
}
void txtLive(void*, char* o, uint32_t n) {
    std::string t;
    for (int w : {LUCIA, JASON}) {
        uint32_t f[6];
        t += whoName(w);
        if (g_rec[w].S && recOk(w, f)) {
            const int p = int32_t(f[3]);
            t += std::string(": ") + kVanillaName[levelOf(f)] + (p > 0 ? " (+1 tonight)" : p < 0 ? " (-1 tonight)" : "");
        } else {
            t += g_findBusy ? ": looking" : ": not found";
        }
        if (w == LUCIA) t += ", ";
    }
    snprintf(o, n, "%s", t.c_str());
}

// ---- the fitness script's level report ---------------------------------------------------------------------------
// STATS::_STAT_HUMAN_ATTRIBUTE_CHANGED(owner, attribute, value): its handler calls game+0447CC90, a 5-byte jump to
// game+03336210 followed by int3 padding (1.0.2.1). The thunk is pointed at hookAttr, which calls 03336210 itself with
// the same arguments (the level possibly put back, see holdReport).
constexpr uint32_t kAttrThunk = 0x0447CC90, kAttrTarget = 0x03336210;
struct AttrRec { uint32_t ch; int32_t value; };
AttrRec g_attrRing[64];
volatile LONG g_attrHead = 0;
LONG g_attrTail = 0;
uint8_t g_attrOrig[16];
volatile LONG g_inAttr = 0, g_inSet = 0;
void __fastcall hookAttr(uint32_t ch, uint32_t attr, int32_t value, uint64_t r9) {
    InHook in(g_inAttr);
    if (attr == kFatLevelStat) {
        value = holdReport(ch, value);
        const LONG at = InterlockedIncrement(&g_attrHead) - 1;
        if (at - g_attrTail < 64) g_attrRing[uint32_t(at) % 64] = {ch, value};
    }
    reinterpret_cast<void(__fastcall*)(uint32_t, uint32_t, int32_t, uint64_t)>(g_base + kAttrTarget)(ch, attr, value, r9);
}
bool patchQuiet(uint8_t* at, const uint8_t* bytes, size_t n);
bool hookAttrThunk() {
    if (g_attrHooked) return true;
    uint8_t* t = reinterpret_cast<uint8_t*>(g_base + kAttrThunk);
    uint8_t cur[16];
    if (!peek(uintptr_t(t), cur, 16)) return false;
    int32_t rel = 0;  // E9 rel32 to 03336210, then 11 bytes of int3
    memcpy(&rel, cur + 1, 4);
    if (cur[0] != 0xE9 || uintptr_t(t + 5 + rel) != g_base + kAttrTarget) return false;
    for (int i = 5; i < 16; ++i) if (cur[i] != 0xCC) return false;
    memcpy(g_attrOrig, cur, 16);
    uint8_t patch[16] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp [hookAttr]
    const uintptr_t to = reinterpret_cast<uintptr_t>(&hookAttr);
    memcpy(patch + 6, &to, 8);
    patch[14] = patch[15] = 0xCC;
    for (int tries = 0; tries < 5; ++tries)
        if (patchQuiet(t, patch, 16)) return g_attrHooked = true;
    return false;
}
void unhookAttrThunk() {
    if (!g_attrHooked) return;
    for (int tries = 0; tries < 200; ++tries)
        if (patchQuiet(reinterpret_cast<uint8_t*>(g_base + kAttrThunk), g_attrOrig, 16)) { g_attrHooked = false; break; }
    if (g_attrHooked || !waitOut(g_inAttr)) pinModule("the level report hook is still in use");
}
// The level each report gives (already put back where held): the game's own level of that character.
void drainAttr() {
    const LONG head = g_attrHead;
    while (g_attrTail < head) {
        if (head - g_attrTail > 64) { g_attrTail = head - 64; continue; }
        const AttrRec r = g_attrRing[uint32_t(g_attrTail++) % 64];
        const int owner = ownerWho(r.ch);
        if (owner < 0 || r.value < 0 || r.value > kVanillaMax) continue;
        State& st = g_st[owner];
        if (st.vanilla == r.value) continue;
        logf("%s: the game reports fat level %s (was %s here)", whoName(owner), kVanillaName[r.value], st.vanilla < 0 ? "?" : kVanillaName[st.vanilla]);
        st.vanilla = r.value;
        g_dirty = true;
    }
}

// ---- the pause menu's "Jason & Lucia" page ----
// Its two are peds of the game's pool like any other, with the two's own models, made when the menu opens and given the
// game's plain bodies. The tick (the game's scripts) stands still then, so they are found and shaped on the threads posing
// skeletons, which go on. Nothing of the game is called from there: plain reads and the values' floats.
std::atomic<ULONGLONG> g_tickMs{0};  // when the tick last ran
std::atomic<bool> g_menuBusy{false};
std::atomic<int> g_menuSeen{0};      // for the log
std::vector<Hold> g_menuPeds;        // only with g_menuBusy taken, or by the tick
uintptr_t entityQuiet(uint32_t id) {  // what kEntityFromId does, by reading alone
    const uintptr_t p = g_base + 0x4D9FA6C + 98695492 + size_t((id >> 17) & 31) * 568;
    uint32_t n = 0;
    uint8_t slot = 0xFF;
    uintptr_t index = 0, cols = 0, at = 0, size = 0, out = 0;
    uint16_t ix = 0xFFFF;
    if (!rd(p + 20, n) || !n || !rd(p + 56, slot)) return 0;
    if (slot == 0xFF || !rd(p + 32, index) || !rd(index + 2 * (size_t(n) * (id & 0x1FFFF) + slot), ix) || ix == 0xFFFF) return 0;
    if (!rd(p + 48, cols) || !rd(cols + size_t(slot) * 16, at) || !rd(cols + size_t(slot) * 16 + 8, size)) return 0;
    return rd(size_t(ix) * size + at + 48, out) ? out : 0;
}
uintptr_t storeFrom(uintptr_t ent) {
    uint8_t t3 = 0, t1 = 0, t2 = 0;
    if (!ent || !rd(g_base + kType3, t3) || !rd(g_base + kType1, t1) || !rd(g_base + kType2, t2)) return 0;
    const uintptr_t x = component(ent, t3);
    uintptr_t obj = 0, c = 0, s = 0;
    if (!x || !rd(x + 8, obj) || !obj) return 0;
    const uintptr_t a = component(obj, t1);
    uint8_t i = 0xFF;
    if (!a || !rd(a + 0x18, c) || !c || !rd(c + 0xC0 + t2, i) || i == 0xFF || !rd(c + 0x10 + size_t(i) * 8, s)) return 0;
    return s;
}
uintptr_t storeQuiet(uintptr_t ped) {
    uint32_t ecs = 0;
    return ped && rd(ped + kEcsOff, ecs) && ecs ? storeFrom(entityQuiet(ecs)) : 0;
}
bool poke(uintptr_t a, float v) {
    __try {
        *reinterpret_cast<volatile float*>(a) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Values straight into the store, where they differ.
void putDofs(Hold& h, const Vec& want) {
    uintptr_t list = 0, frame = 0;
    uint32_t n = 0;
    if (!rd(h.store + 0x20, list) || !rd(h.store + 0x50, n) || n == 0 || n > 50000 || !rd(h.store + 0x68, frame) || !frame) return;
    for (uint32_t k = 0; k < n; ++k) {
        uint32_t id = 0, ty = 0;
        uint16_t slot = 0;
        if (!rd(list + k * 12, id) || !rd(list + k * 12 + 4, ty) || !rd(list + k * 12 + 0xA, slot)) return;
        if (ty != kBodyDof || h.letGo.count(id)) continue;
        auto w = want.find(id);
        float now = 0;
        if (w == want.end() || !rd(frame + size_t(slot) * 4, now) || !std::isfinite(now)) continue;
        if (std::fabs(now - w->second) <= 1e-4f || poke(frame + size_t(slot) * 4, w->second)) h.written[id] = w->second;
    }
}
bool tickStale() { return GetTickCount64() - g_tickMs.load() > 500; }
void menuWork() {
    static std::vector<std::pair<uintptr_t, uintptr_t>> last;  // ped and store, the pass before
    uintptr_t vt = 0, pool = 0, arr = 0;
    uint32_t stride = 0;
    if (!g_main.ped || !rd(g_base + kPedPoolRva, pool) || !rd(pool, arr) || !rd(pool + 8, stride) || stride < 0x100 || stride > 0x10000) return;
    if (!rd(g_main.ped, vt) || vt < g_base || vt >= g_base + kImageSize) return;
    auto held = [](uintptr_t ped) {
        if (ped == g_main.ped) return true;
        for (auto* l : {&g_twins, &g_others})
            for (auto& t : *l)
                if (t.ped == ped) return true;
        return false;
    };
    std::vector<std::pair<uintptr_t, uintptr_t>> now;
    for (int i = 0; i < 4096; ++i) {
        const uintptr_t ped = poolObject(arr, stride, i);
        uintptr_t v = 0;
        if (!rd(ped, v)) break;
        const uintptr_t m = v == vt ? modelRecord(ped) : 0;
        const int w = !m ? -1 : m == g_model[JASON] ? JASON : m == g_model[LUCIA] ? LUCIA : -1;
        if (w < 0 || held(ped)) continue;
        const uintptr_t store = storeQuiet(ped);
        if (!store) continue;
        now.push_back({ped, store});
        if (std::find(last.begin(), last.end(), now.back()) == last.end()) continue;  // there for a moment at least
        Vec body;
        if (!readDofs(store, body) || body.size() < 20) continue;
        Hold* h = nullptr;
        for (auto& t : g_menuPeds)
            if (t.ped == ped) h = &t;
        if (!h || h->store != store) {
            if (!h) g_menuPeds.push_back(Hold{}), h = &g_menuPeds.back(), g_menuSeen.fetch_add(1);
            *h = Hold{};
            h->ped = ped, h->model = m, h->store = store;
        }
        syncOwn(*h, body);
        const int stage = stageOf(w);
        if (stage > kVanillaMax || kitsRead(w)) putDofs(*h, targets(w, stage, h->own, 0, musclePart(w, realOurs(w)), ped));
    }
    last.swap(now);
}
void menuTick() {  // from the posing threads, every pose
    if (!tickStale() || !g_enabled || g_gameState <= 0 || g_fault) return;
    static std::atomic<ULONGLONG> next{0};
    const ULONGLONG t = GetTickCount64();
    if (t < next.load(std::memory_order_relaxed) || g_menuBusy.exchange(true)) return;
    next.store(t + 100);
    if (tickStale()) menuWork();  // (looked at again now that the tick would wait)
    g_menuBusy.store(false);
}
void menuTickOver() {  // the tick runs again: it takes over, and waits for a pass under way
    g_tickMs.store(GetTickCount64());
    for (int i = 0; i < 200 && g_menuBusy.load(); ++i) Sleep(1);
    if (!g_menuBusy.load() && !g_menuPeds.empty()) g_menuPeds.clear();
    static int said = 0;
    if (const int n = g_menuSeen.load(); n != said) logf("pause menu: %d of its characters shaped", n - said), said = n;
}

// The page's weight. The story script (069) has it as fixed pounds per body type (Lucia 120 to 155, 134 at fat High; Jason 200 to 237)
// and has the game make a text of it: label F180DAF4 with the number as its one argument, by the native at
// game+37589B0 (its arguments: {context, label, values}; values: +8 how many, the first at +0x28: an
// object {its type, whose +0x1C is 8000000B for a whole number; +8 the number}). The label's text is "~1ew~": a weight, in the units set.
// The number is changed on the way in; which of the two it is of is told by the number.
constexpr uint32_t kMakeText = 0x037589B0, kWeightLabel = 0xF180DAF4;
const uint8_t kSigText[18] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x78, 0x44, 0x48, 0x8D};
constexpr size_t kTextPatch = 14;  // whole instructions, none tied to their place (the flags the next one reads stay)
uint8_t* g_textTramp = nullptr;
bool g_textHooked = false;
volatile LONG g_inText = 0;
struct WeightSeen { int from, to; uint32_t raw[16]; };
WeightSeen g_weightSeen[8];
volatile LONG g_weightN = 0, g_weightReady = 0;
// Asked for on a thread of the game's, so it has numbers of its own: weight = a * the game's + b, made when the bodies change.
std::atomic<float> g_weightA[2][kAllStages], g_weightB[2][kAllStages];
void publishWeights() {
    for (int w = 0; w < 2; ++w)
        for (int st = 0; st < kAllStages; ++st) {
            const bool low = st >= kStages;
            const float to = low ? g_lean[w].s.weight : g_body[w].s.weight, t = to > 0 ? (low ? lowPart(st) : partOf(st)) : 0.f;  // (none given: the game's)
            g_weightA[w][st] = 1.f - t, g_weightB[w][st] = to * t;
        }
}
std::atomic<float> g_weightShare[2] = {1.f, 1.f}, g_weightMore[2] = {0.f, 0.f};  // the muscles: the fat's part kept, pounds added
void weightTick() {  // each tick: the muscle levels the bodies were dressed for
    for (int w = 0; w < 2; ++w) {
        const float m = musclePart(w, realOurs(w));
        g_weightShare[w] = fatShare(w, m), g_weightMore[w] = g_muscle[w].s.ok ? g_muscle[w].s.weight * addedPart(w, m) : 0.f;
    }
}
float stageWeight(int who, int stage, float game) {
    if (stage < 0) return game;
    const float fat = g_weightA[who][stage] * game + g_weightB[who][stage];
    return game + (fat - game) * g_weightShare[who].load() + g_weightMore[who];
}
int ourWeight(int lb) {
    if (!g_enabled || lb < 100 || lb > 290) return lb;
    const int w = lb < 165 ? LUCIA : JASON;
    return int(std::lround(stageWeight(w, stageOf(w), float(lb))));
}
void noteWeight(uintptr_t values, int from, int to) {
    static int last[2] = {-1, -1};
    if (from == last[0] && to == last[1]) return;
    last[0] = from, last[1] = to;
    const LONG i = InterlockedIncrement(&g_weightN) - 1;
    if (i >= 8) return;
    g_weightSeen[i].from = from, g_weightSeen[i].to = to;
    peek(values, g_weightSeen[i].raw, sizeof g_weightSeen[i].raw);
    InterlockedIncrement(&g_weightReady);
}
// Where the number lies, with ours in it, and the game's own for afterwards; 0: not the weight, or nothing to change.
std::atomic<int> g_pageWho{-1};  // whose page is being built, from its weight row to its Body Fat row
uintptr_t weightArg(uintptr_t ctx, int32_t& own) {
    uintptr_t args = 0, values = 0, box = 0, type = 0;
    uint32_t label = 0, n = 0, kind = 0;
    if (!rd(ctx, args) || !rd(args + 8, label) || label != kWeightLabel || !rd(args + 0x10, values) || !rd(values + 8, n)) return 0;
    if (n != 1 || !rd(values + 0x28, box) || !rd(box, type) || !rd(type + 0x1C, kind) || kind != 0x8000000Bu || !rd(box + 8, own)) {
        noteWeight(values, -1, int(kind));
        return 0;
    }
    const int v = ourWeight(own);
    g_pageWho.store(own < 100 || own > 290 ? -1 : own < 165 ? LUCIA : JASON);
    noteWeight(values, own, v);
    return v != own && recPut(box + 8, uint32_t(v)) ? box + 8 : 0;
}
// The muscle stages in the game's texts of strength. "Level ~1~/~2~" of the Fitness app (two whole numbers) is also cardio's and focus's:
// each writes its text into a field of the page, and the field's address lies on the script's stack just below the arguments;
// strength's is followed 16 bytes on by cardio's, made right after it. (The message
// "Reached level ~1~/~2~!" isn't made here: rewordTick.)
bool g_namesOn = true;
constexpr uint32_t kLevelLabel = 0xE06BC5FEu;
std::atomic<int> g_levelNow{0}, g_levelTop{0}, g_levelGame{0};  // what is shown for the played character (0: the game's numbers), and the game's own level 1..5
std::atomic<uintptr_t> g_strengthField{0};
struct TwoNumbers { uintptr_t at[2] = {}; uint32_t was[2] = {}; };
bool boxOf(uintptr_t values, int i, uintptr_t& at, uint32_t& v) {
    uintptr_t box = 0;
    return rd(values + 0x28 + i * 8, box) && rd(box + 8, v) && (at = box + 8) != 0;
}
bool strengthText(uintptr_t ctx, TwoNumbers& t) {
    uintptr_t args = 0, values = 0, field = 0;
    uint32_t label = 0, n = 0;
    const int now = g_levelNow.load(), top = g_levelTop.load(), game = g_levelGame.load();
    if (!g_namesOn || !g_enabled || now <= 0 || !rd(ctx, args) || !rd(args + 8, label) || label != kLevelLabel) return false;
    if (!rd(args + 0x10, values) || !rd(values + 8, n) || n != 2 || !boxOf(values, 0, t.at[0], t.was[0]) || !boxOf(values, 1, t.at[1], t.was[1])) return false;
    const int level = int(t.was[0]);
    if (level < 1 || level > 5) return false;
    int show = level;
    const uint32_t total = uint32_t(top);
    if (t.was[1] < 4 || t.was[1] > 5 || !rd(args - 8, field)) return false;
    static uintptr_t last = 0;
    const uintptr_t before = last;
    last = field;
    if (field == before + 16) g_strengthField.store(before);  // cardio, after strength
    const uintptr_t mine = g_strengthField.load();
    if (field == mine + 16 || field == mine + 32) return false;
    if (field != mine && (field == before + 16 || level != game)) return false;  // a page not seen yet: strength's level is known
    if (level >= 4) show = std::max(now, 4);
    return recPut(t.at[0], uint32_t(show)) && recPut(t.at[1], total);
}
void __fastcall hookText(uintptr_t ctx) {
    InHook in(g_inText);
    int32_t own = 0;
    const uintptr_t at = weightArg(ctx, own);
    TwoNumbers two;
    const bool level = !at && strengthText(ctx, two);
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(g_textTramp)(ctx);
    if (at) recPut(at, uint32_t(own));
    if (level) for (int i = 0; i < 2; ++i) recPut(two.at[i], two.was[i]);
}
bool patchQuiet(uint8_t* at, const uint8_t* bytes, size_t n);
// Another mod's hook already in front of a function of the game (VISE 0.8.0's NearHook: a 5-byte jmp rel32 to a stub of its own near the
// game, its trampoline running the first bytes and going on behind them, which are left as the game has them). Then only those 5 bytes are
// pointed at a stub of ours, and our hook goes on to where they led: ours, then the other mod's, then the game's. GitHub issue 11.
struct Chain { uint8_t* at = nullptr; uint8_t was[5] = {}, mine[5] = {}; };
uint8_t* allocNear(uintptr_t to, size_t n) {  // within a jmp rel32 of `to`
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity, reach = 0x7FF00000u;
    for (int dir : {-1, 1})
        for (uintptr_t a = (to & ~(gran - 1)) + (dir > 0 ? gran : 0), steps = 0; steps < reach / gran; ++steps, a = dir > 0 ? a + gran : a - gran) {
            if (a < uintptr_t(si.lpMinimumApplicationAddress) || a > uintptr_t(si.lpMaximumApplicationAddress)) break;
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi) || mbi.State != MEM_FREE || mbi.RegionSize < n) continue;
            if (void* p = VirtualAlloc(reinterpret_cast<void*>(a), n, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return static_cast<uint8_t*>(p);
        }
    return nullptr;
}
// tgt starts with another's jmp rel32 and from byte 5 on is the game's (sig): our hook in front of it; tramp: where the hook goes on.
bool chainIn(uint8_t* tgt, const uint8_t* sig, size_t n, void* hook, uint8_t*& tramp, Chain& c) {
    uint8_t cur[32] = {};
    if (n > sizeof cur || !peek(uintptr_t(tgt), cur, n) || cur[0] != 0xE9 || memcmp(cur + 5, sig + 5, n - 5) != 0) return false;
    int32_t rel = 0;
    memcpy(&rel, cur + 1, 4);
    const uintptr_t next = uintptr_t(tgt) + 5 + rel;
    uint8_t* const block = allocNear(uintptr_t(tgt), 64);
    if (!block) return false;
    const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp [rip]: the address follows
    const uintptr_t to = uintptr_t(hook);
    memcpy(block, jmp, 6), memcpy(block + 6, &to, 8);
    memcpy(block + 32, jmp, 6), memcpy(block + 38, &next, 8);
    FlushInstructionCache(GetCurrentProcess(), block, 64);
    const int64_t d = int64_t(uintptr_t(block)) - int64_t(uintptr_t(tgt) + 5);
    if (d < INT32_MIN || d > INT32_MAX) return false;
    const int32_t d32 = int32_t(d);
    c.at = tgt, memcpy(c.was, cur, 5), c.mine[0] = 0xE9, memcpy(c.mine + 1, &d32, 4);
    tramp = block + 32;
    for (int i = 0; i < 5; ++i)
        if (patchQuiet(tgt, c.mine, 5)) return true;
    c.at = nullptr;
    return false;
}
// The other's jump back, while the one there is still ours.
bool chainOut(Chain& c) {
    uint8_t cur[5] = {};
    if (!c.at || !peek(uintptr_t(c.at), cur, 5) || memcmp(cur, c.mine, 5) != 0) return false;
    for (int i = 0; i < 200; ++i)
        if (patchQuiet(c.at, c.was, 5)) { c.at = nullptr; return true; }
    return false;
}
Chain g_textChain, g_rowChain;
bool hookMakeText() {
    if (g_textHooked) return true;
    uint8_t* tgt = reinterpret_cast<uint8_t*>(g_base + kMakeText);
    if (!sigOk(kMakeText, kSigText, sizeof kSigText)) {
        if (!chainIn(tgt, kSigText, sizeof kSigText, reinterpret_cast<void*>(&hookText), g_textTramp, g_textChain)) return false;
        logf("the page's weight: another mod's hook is there (VISE?): ours goes in front of it");
        return g_textHooked = true;
    }
    if (!g_textTramp) {
        g_textTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!g_textTramp) return false;
        memcpy(g_textTramp, kSigText, kTextPatch);
        const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
        memcpy(g_textTramp + kTextPatch, jmp, 6);
        const uintptr_t back = uintptr_t(tgt + kTextPatch);
        memcpy(g_textTramp + kTextPatch + 6, &back, 8);
        FlushInstructionCache(GetCurrentProcess(), g_textTramp, 64);
    }
    uint8_t patch[kTextPatch] = {0xFF, 0x25, 0, 0, 0, 0};
    const uintptr_t to = reinterpret_cast<uintptr_t>(&hookText);
    memcpy(patch + 6, &to, 8);
    for (int i = 0; i < 5 && !g_textHooked; ++i) g_textHooked = patchQuiet(tgt, patch, kTextPatch);
    return g_textHooked;
}
void unhookMakeText() {
    if (!g_textHooked) return;
    if (g_textChain.at) g_textHooked = !chainOut(g_textChain);
    else for (int i = 0; i < 200 && g_textHooked; ++i) g_textHooked = !patchQuiet(reinterpret_cast<uint8_t*>(g_base + kMakeText), kSigText, kTextPatch);
    if (g_textHooked || !waitOut(g_inText)) pinModule("the text hook is still in use");  // (the trampoline is never freed)
}
void drainWeights() {
    static int said = 0;
    for (; said < std::min(8, int(g_weightReady)); ++said) {
        const WeightSeen& w = g_weightSeen[said];
        logf("the page's weight: %d lb shown as %d (values %X %X %X %X | %X %X %X %X | %X %X %X %X)", w.from, w.to, w.raw[0], w.raw[1], w.raw[2], w.raw[3], w.raw[4], w.raw[5], w.raw[6], w.raw[7], w.raw[8], w.raw[9], w.raw[10], w.raw[11]);
    }
}

// ---- the setter hook: body values replaced as the game writes them --------------------------
// The game's setter (0x04F95310) starts with 16 bytes of whole, position-independent instructions (eight pushes and a
// sub rsp): they are replaced by a jump to our hook, which swaps in our values and goes on through a trampoline that runs
// those 16 bytes, then jumps back. Written with every other thread suspended and none inside those bytes.
struct SetRec { uintptr_t store, ret; uint32_t id; float v; bool sub; };

// What the hook puts in place of the game's own values: per store (the played character, its twins and the other character), the stage's
// value for each control. Two copies; the tick fills the one not in use, then switches.
struct SubTable { uintptr_t store; uint32_t n; uint32_t id[64]; float v[64]; };
constexpr int kSubStores = 16;
SubTable g_sub[2][kSubStores];
volatile LONG g_subCur = 0;
constexpr uint32_t kLookBuilderRet = 0x01184325;  // where the game's look builder calls the setter from (1.0.2.1)
constexpr uint32_t kLookResetRet = 0x03998155;    // where it first sets every control to 0, just before (1.0.2.1)
constexpr uint32_t kRing = 8192;
SetRec g_ring[kRing];
volatile LONG g_ringHead = 0;
LONG g_ringTail = 0;
volatile LONG g_ringLost = 0;
uint8_t* g_tramp = nullptr;
bool g_setHooked = false;
uint8_t g_setOrig[16];

void __fastcall hookSet(uintptr_t store, uint64_t id, float v, uint64_t r9) {
    InHook in(g_inSet);
    float out = v;
    if (!t_ours && kindOf(uint32_t(id)) >= 0) {
        bool sub = false;
        const SubTable* tb = g_sub[g_subCur & 1];
        for (int k = 0; k < kSubStores && !sub; ++k) {
            if (tb[k].store != store) continue;
            for (uint32_t i = 0; i < tb[k].n; ++i)
                if (tb[k].id[i] == uint32_t(id)) { out = tb[k].v[i], sub = true; break; }
            break;
        }
        const LONG at = InterlockedIncrement(&g_ringHead) - 1;
        if (at - g_ringTail < LONG(kRing)) {
            SetRec& r = g_ring[uint32_t(at) % kRing];
            r.store = store, r.id = uint32_t(id), r.v = v, r.sub = sub;
            r.ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
        } else {
            InterlockedIncrement(&g_ringLost);
        }
    }
    reinterpret_cast<void(__fastcall*)(uintptr_t, uint64_t, float, uint64_t)>(g_tramp)(store, id, out, r9);
}

// Writes `bytes` over `at` with every other thread of the process suspended and none of them inside it.
bool patchQuiet(uint8_t* at, const uint8_t* bytes, size_t n) {
    std::vector<HANDLE> threads;
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    THREADENTRY32 te{sizeof te};
    std::vector<DWORD> ids;
    ids.reserve(512);
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == pid && te.th32ThreadID != self) ids.push_back(te.th32ThreadID);
    CloseHandle(snap);
    threads.reserve(ids.size());  // nothing may be allocated below: a suspended thread can hold the heap's lock
    bool clear = true;
    for (DWORD id : ids) {
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id);
        if (!h) continue;
        if (SuspendThread(h) == DWORD(-1)) { CloseHandle(h); continue; }
        threads.push_back(h);
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(h, &ctx) && ctx.Rip >= uintptr_t(at) && ctx.Rip < uintptr_t(at) + n) clear = false;
    }
    bool done = false;
    if (clear) {
        DWORD old = 0;
        if (VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(at, bytes, n);
            FlushInstructionCache(GetCurrentProcess(), at, n);
            VirtualProtect(at, n, old, &old);
            done = true;
        }
    }
    for (HANDLE h : threads) ResumeThread(h), CloseHandle(h);
    return done;
}
bool hookSetter() {
    if (g_setHooked) return true;
    uint8_t* tgt = reinterpret_cast<uint8_t*>(g_base + kSetParam);
    if (!sigOk(kSetParam, kSigSet, sizeof kSigSet)) return false;
    if (!g_tramp) {
        g_tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!g_tramp) return false;
        memcpy(g_tramp, tgt, 16);
        const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
        memcpy(g_tramp + 16, jmp, 6);
        const uintptr_t back = uintptr_t(tgt + 16);
        memcpy(g_tramp + 22, &back, 8);
        FlushInstructionCache(GetCurrentProcess(), g_tramp, 64);
    }
    memcpy(g_setOrig, tgt, 16);
    uint8_t patch[16] = {0xFF, 0x25, 0, 0, 0, 0};
    const uintptr_t to = reinterpret_cast<uintptr_t>(&hookSet);
    memcpy(patch + 6, &to, 8);
    patch[14] = patch[15] = 0x90;
    g_setTarget = g_tramp;  // our own calls skip the hook
    for (int tries = 0; tries < 5; ++tries)
        if (patchQuiet(tgt, patch, 16)) {
            g_setHooked = true;
            return true;
        }
    g_setTarget = nullptr;
    return false;
}
void unhookSetter() {
    if (!g_setHooked) return;
    for (int tries = 0; tries < 200; ++tries)
        if (patchQuiet(reinterpret_cast<uint8_t*>(g_base + kSetParam), g_setOrig, 16)) {
            g_setHooked = false;
            break;
        }
    // (the trampoline is never freed: a thread may still be on its way out through it)
    if (g_setHooked || !waitOut(g_inSet)) pinModule("the body setter hook is still in use");
}

bool g_otherBuild = false;  // the look builder dressed a body we don't hold (a new twin?)
// Returns true when the game's own value of a control on the played character changed (values the hook replaced
// never reach the store, so they are taken from here).
bool drainSetLog() {
    const LONG head = g_ringHead;
    bool mainChanged = false;
    while (g_ringTail < head) {
        if (head - g_ringTail > LONG(kRing)) { g_ringTail = head - kRing; continue; }
        const SetRec r = g_ring[uint32_t(g_ringTail) % kRing];
        ++g_ringTail;
        Hold* h = r.store == g_main.store && r.store ? &g_main : nullptr;
        for (auto& t : g_twins) if (!h && t.store && t.store == r.store) h = &t;
        for (auto& t : g_others) if (!h && t.store && t.store == r.store) h = &t;
        // only the look builder writes the game's own preset; other writers (the blend between two bodies, the reset to
        // 0) start from what is on the body, i.e. from our values
        if (h && r.sub && r.ret == g_base + kLookBuilderRet) {
            auto o = h->own.find(r.id);
            if (o == h->own.end() || std::fabs(o->second - r.v) > 1e-5f) {
                h->own[r.id] = r.v;
                if (h == &g_main) mainChanged = true;
            }
        }
        // a muscle the preset hasn't got is only reset: that 0 is the game's own value. Taken from the body after a load, ours was
        // on it already and was added twice.
        if (h && r.sub && r.ret == g_base + kLookResetRet && kindOf(r.id) == K_MUSCLE) {
            auto o = h->own.find(r.id);
            if (o == h->own.end() || std::fabs(o->second - r.v) > 1e-5f) {
                h->own[r.id] = r.v;
                if (h == &g_main) mainChanged = true;
            }
        }
        if (!h && r.ret == g_base + kLookBuilderRet) g_otherBuild = true;
    }
    g_ringLost = 0;
    return mainChanged;
}

// The hook's table for the next calls: the played character's and each twin's held values.
void publishSubs(bool clear) {
    const LONG next = (g_subCur + 1) & 1;
    SubTable* tb = g_sub[next];
    int k = 0;
    auto put = [&](const Hold& h) {
        if (k >= kSubStores || !h.store || h.written.empty()) return;
        SubTable& t = tb[k++];
        t.store = h.store;
        t.n = 0;
        for (auto& w : h.written) {
            if (t.n >= 64) break;
            if (h.letGo.count(w.first)) continue;
            t.id[t.n] = w.first, t.v[t.n] = w.second, ++t.n;
        }
    };
    if (!clear) {
        put(g_main);
        for (auto& t : g_twins) put(t);
        for (auto& t : g_others) put(t);
    }
    for (int i = k; i < kSubStores; ++i) tb[i].store = 0, tb[i].n = 0;
    InterlockedExchange(&g_subCur, next);
}

// ============================================================================================
//  Fitness app names: the game's fat level labels show the stage
// ============================================================================================
// The fitness settings' fat level list (list 0) names each level by a text label hash, two per level (1.0.2.1, the
// same for Lucia and Jason). A loaded text table holds a 16-byte entry per label, {vtable, words}, read each time the
// label is shown. Found with the game's own lookup under its text lock, an entry is pointed at our words (kept in
// memory that is never freed) and given back the game's on exit; about once a second it is pointed again (the game
// reloads tables). Method and patterns from VISE (core/src/text_labels.cpp, profiles/1.0.2.1.json, MIT, letilav0).
struct TextEntry { const void* const* vtable; const char* words; };
struct TextApi {
    void* lockObj = nullptr;
    void (*lock)(void*) = nullptr;
    void (*unlock)(void*) = nullptr;
    TextEntry* (*find)(uint64_t*, uint32_t, bool, void*) = nullptr;
    const void* getWords = nullptr;
    int state = 0;  // 0 not set up, 1 ok, -1 not usable
} g_txt;
// The Fitness app's body line: "~b~~1~~b~~n~Muscle - ~2~~n~Body Fat - ~3~" (English), ~3~ filled with the fat level's
// word (a label shared with the muscle levels). Our words: the game's own text with its last ~3~ replaced by the
// stage name, one copy per stage, built again if the game's text changes (another language).
constexpr uint32_t kFitLabel = 0x2F2D47F5u;
constexpr size_t kWordsEach = 256;
constexpr int kLevels = 12;            // muscle level texts: 0 the game's word, then Level 1 to 11
char* g_words = nullptr;              // kLevels x kStages texts of kWordsEach bytes; never freed (the game may hold a pointer)
constexpr uint32_t kLevelWord = 0x07FC26FFu;  // "Level ~1~"
char g_levelWord[64] = "";            // the game's words of it
const char* g_fitOrig = nullptr;      // the game's words
char g_fitSeen[kWordsEach] = "";      // a copy of them

// A byte pattern ("48 8B ?? ..") in the game's committed code; 0 when not found or found twice.
size_t findBytes(const uint8_t* p, size_t n, const uint8_t* pat, const uint8_t* mask, size_t m, size_t* second) {
    size_t hit = SIZE_MAX;
    __try {
        for (size_t i = 0; i + m <= n; ++i) {
            if (p[i] != pat[0]) continue;
            size_t k = 1;
            while (k < m && (!mask[k] || p[i + k] == pat[k])) ++k;
            if (k < m) continue;
            if (hit == SIZE_MAX) hit = i;
            else { *second = i; break; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return hit;
}
uintptr_t scanGame(const char* text) {
    uint8_t pat[96], mask[96];
    size_t m = 0;
    for (const char* c = text; *c && m < sizeof pat;) {
        if (*c == ' ') { ++c; continue; }
        if (c[0] == '?') { pat[m] = 0, mask[m++] = 0; c += 2; continue; }
        pat[m] = uint8_t(strtoul(std::string(c, 2).c_str(), nullptr, 16)), mask[m++] = 1;
        c += 2;
    }
    uintptr_t found = 0;
    int count = 0;
    uintptr_t a = g_base;
    MEMORY_BASIC_INFORMATION mi{};
    while (a < g_base + kImageSize && VirtualQuery(reinterpret_cast<void*>(a), &mi, sizeof mi)) {
        const uintptr_t base = uintptr_t(mi.BaseAddress), size = mi.RegionSize;
        if (mi.State == MEM_COMMIT && (mi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE))) {
            size_t second = SIZE_MAX;
            const size_t at = findBytes(reinterpret_cast<const uint8_t*>(base), size, pat, mask, m, &second);
            if (at != SIZE_MAX) found = base + at, ++count;
            if (second != SIZE_MAX) ++count;
        }
        a = base + size;
    }
    return count == 1 ? found : 0;
}
uintptr_t rel32At(uintptr_t at) {
    int32_t d = 0;
    return peek(at, &d, 4) ? at + 4 + d : 0;
}
bool bytesAre(uintptr_t at, const char* text) {
    uint8_t pat[64], mask[64];
    size_t m = 0;
    for (const char* c = text; *c && m < sizeof pat;) {
        if (*c == ' ') { ++c; continue; }
        if (c[0] == '?') { pat[m] = 0, mask[m++] = 0; c += 2; continue; }
        pat[m] = uint8_t(strtoul(std::string(c, 2).c_str(), nullptr, 16)), mask[m++] = 1;
        c += 2;
    }
    uint8_t cur[64];
    if (!at || !peek(at, cur, m)) return false;
    for (size_t i = 0; i < m; ++i) if (mask[i] && cur[i] != pat[i]) return false;
    return true;
}
bool textSetup() {
    if (g_txt.state) return g_txt.state > 0;
    g_txt.state = -1;
    const uintptr_t exists = scanGame("56 57 53 48 83 EC 30 48 8D 3D ?? ?? ?? ?? 89 CE 48 89 F9 E8 ?? ?? ?? ?? 48 B8 00 00 00 00 FF FF FF FF");
    const uintptr_t lockObj = exists ? rel32At(exists + 0x0A) : 0, lock = exists ? rel32At(exists + 0x14) : 0;
    const uintptr_t wordsOf = exists ? rel32At(exists + 0x30) : 0, unlock = exists ? rel32At(exists + 0x3E) : 0;
    const uintptr_t find = wordsOf ? rel32At(wordsOf + 0x0D) : 0;
    const uintptr_t getWords = scanGame("48 8B 41 08 C5 F8 57 C0 49 89 40 18 C4 C1 78 11 00 66 41 C7 40 10 00 00 48 83 79 08 00 0F 95 C0 C3");
    // The words lookup and the table search may have another mod's jump at their start (Custom Radio's, VISE's): what follows must be the game's.
    // Both are only called (the search) or read (the call in the lookup), never changed here.
    auto jumped = [](uintptr_t at) { return bytesAre(at, "E9") || bytesAre(at, "FF 25 00 00 00 00") || bytesAre(at, "48 B8 ?? ?? ?? ?? ?? ?? ?? ?? FF E0"); };
    // larp-more-better puts its own jump on the lock (5 bytes, then int3 up to byte 12): the game's own calls go there too, so ours may.
    const bool okLock = bytesAre(lock, "41 57 41 56 56 57 55 53 48 83 EC 28 8B 69 1C 48") || (jumped(lock) && bytesAre(lock + 12, "8B 69 1C 48"));
    const bool okUnlock = bytesAre(unlock, "48 8B 01 FF 49 10 75 ?? 49 B8 00 00 00 00 FF FF") || (jumped(unlock) && bytesAre(unlock + 8, "49 B8 00 00 00 00 FF FF"));
    const bool okWords = bytesAre(wordsOf, "56 57 53 48 83 EC 40 45 31 C9 31 F6 E8 ?? ?? ?? ??") || (jumped(wordsOf) && bytesAre(wordsOf + 0x0C, "E8"));
    const bool okFind = bytesAre(find, "41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 78 C5 F9 7F 74 24 60") || (jumped(find) && bytesAre(find + 16, "C5 F9 7F 74 24 60"));
    if (!exists || !getWords || !okLock || !okWords || !okUnlock || !okFind) {
        logf("Fitness app names: the game's text lookup wasn't found (text at game+%llX; %s%s%s%s%s%s): names stay the game's",
             (unsigned long long)(exists ? exists - g_base : 0), exists ? "" : "text not found ", getWords ? "" : "words not found ", okLock ? "" : "lock ",
             okWords ? "" : "words lookup ", okUnlock ? "" : "unlock ", okFind ? "" : "table search");
        return false;
    }
    if (jumped(find) || jumped(wordsOf) || jumped(lock) || jumped(unlock)) logf("Fitness app names: another mod's or the layer's hook is on the text lookup: gone through it");
    g_txt.lockObj = reinterpret_cast<void*>(lockObj);
    g_txt.lock = reinterpret_cast<void (*)(void*)>(lock);
    g_txt.unlock = reinterpret_cast<void (*)(void*)>(unlock);
    g_txt.find = reinterpret_cast<TextEntry* (*)(uint64_t*, uint32_t, bool, void*)>(find);
    g_txt.getWords = reinterpret_cast<const void*>(getWords);
    g_txt.state = 1;
    return true;
}
bool isOurWords(const char* w) { return g_words && w >= g_words && w < g_words + kLevels * kAllStages * kWordsEach; }

// With the lock held: the label's entry looked up now; its words copied to g_fitSeen, then pointed at `want` (null:
// the game's words). No C++ objects here (structured exception handling).
bool textWork(const char* want, bool* found) {
    __try {
        uint64_t sel = 0xFFFFFFFF00000000ull;  // any loaded table
        TextEntry* e = g_txt.find(&sel, kFitLabel, true, nullptr);
        if (!e || !e->vtable || e->vtable[1] != g_txt.getWords) return true;
        const char* cur = e->words;
        if (!cur) return true;
        *found = true;
        if (!isOurWords(cur)) {
            g_fitOrig = cur;  // the game's own (again, after a reload)
            size_t k = 0;
            while (k + 1 < kWordsEach && cur[k]) g_fitSeen[k] = cur[k], ++k;
            g_fitSeen[k] = 0;
        }
        if (!g_levelWord[0])
            if (TextEntry* l = g_txt.find(&(sel = 0xFFFFFFFF00000000ull), kLevelWord, true, nullptr); l && l->vtable && l->vtable[1] == g_txt.getWords && l->words) {
                size_t k = 0;
                while (k + 1 < sizeof g_levelWord && l->words[k]) g_levelWord[k] = l->words[k], ++k;
                g_levelWord[k] = 0;
            }
        const char* to = want ? want : g_fitOrig;
        if (to && cur != to) *reinterpret_cast<const char* volatile*>(&e->words) = to;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool textLocked(const char* want, bool* found) {
    bool locked = false, ok = true;
    __try {
        g_txt.lock(g_txt.lockObj);
        locked = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (locked) ok = textWork(want, found);
    if (locked) {
        __try {
            g_txt.unlock(g_txt.lockObj);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = false;
        }
    }
    return ok;
}
// Our texts from the game's: false when it has no ~3~.
std::string g_wordsFrom;  // the game's text they were made from
std::string levelName(int stage) {  // "Level 5", in the game's language
    std::string t = g_levelWord;
    const size_t at = t.find("~1~");
    return at == std::string::npos ? "Level " + std::to_string(stage) : t.replace(at, 3, std::to_string(stage));
}
// The level for the texts, at once, as the game says its own; 0: the game's word.
int textLevel(int w) { return g_muscleOn && g_muscleKnown[w] ? std::min(kLevels - 1, muscleLevel(w)) : 0; }
const char* wordsFor(int who) { return g_words + (size_t(textLevel(who)) * kAllStages + stageOf(who)) * kWordsEach; }
bool buildWords() {
    if (g_wordsFrom == g_fitSeen && g_words) return true;
    const std::string t = g_fitSeen;
    const size_t at = t.rfind("~3~");
    if (at == std::string::npos) return false;
    // a new block each time (the game may be reading the old one)
    char* w = static_cast<char*>(VirtualAlloc(nullptr, kLevels * kAllStages * kWordsEach, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!w) return false;
    for (int l = 0; l < kLevels; ++l) {
        std::string head = t.substr(0, at);
        if (const size_t m = head.rfind("~2~"); l && m != std::string::npos) head.replace(m, 3, levelName(l));
        for (int i = 0; i < kAllStages; ++i) snprintf(w + (size_t(l) * kAllStages + i) * kWordsEach, kWordsEach, "%s%s%s", head.c_str(), kStageName[i], t.substr(at + 3).c_str());
    }
    g_words = w;
    g_wordsFrom = t;
    logf("Fitness app: body line \"%s\" shows the stage in place of ~3~", t.c_str());
    return true;
}
// Every second on the script thread: the played character's stage in the Fitness app; the game's words when off.
void namesTick(int who) {
    static double at = 0;
    if (g_now < at) return;
    at = g_now + 1.0;
    if (g_txt.state < 0 || !textSetup()) return;
    const bool on = g_namesOn && g_enabled && who >= 0 && stageOf(who) >= 0;
    bool found = false;
    const char* want = nullptr;
    if (on && g_words && g_wordsFrom == g_fitSeen) want = wordsFor(who);
    if (!textLocked(want, &found)) {
        g_txt.state = -1;
        return logf("Fitness app names: a game call failed: the game's text stays");
    }
    // first sight of the game's text (or a new one): make our texts, set them next second
    if (found && g_fitSeen[0] && g_wordsFrom != g_fitSeen) {
        if (!buildWords()) {
            logf("Fitness app: body line \"%s\" has no ~3~: left as it is", g_fitSeen);
            g_txt.state = -1;
        } else if (on) {
            textLocked(wordsFor(who), &found);  // at once: the app may read it only as it opens
        }
    }
}
void namesRestore() {
    if (g_txt.state <= 0 || !g_fitOrig) return;
    bool found = false;
    textLocked(nullptr, &found);
}

// ---- the pause menu's Body Fat row: the stage's name ----
// After the weight, script 069 func_1e614b makes a row as an object {+0 its label, +0x10 the label of its word} and tells the
// game of each field by the native at game+44CC9A0 (its argument: the field's address). The word of Body Fat is one
// shared with Muscle ("High"), so it can't be reworded: the field gets a label of ours instead, one for each character.
// Labels can't be added, so two of the game's are borrowed: rare fishing messages ("This fish doesn't beat Cal's 9.6 kg
// cobia.." and "9.1 kg permit.."), given back when the scripts have run on for a few seconds after the page was built.
constexpr uint32_t kRowField = 0x044CC9A0, kBodyFatLabel = 0x453BA79D, kMuscleLabel = 0x789248E5;
constexpr uint32_t kLent[6] = {0xFDBAFF06, 0x0EDC8CBE, 0x0E03CC74, 0xEA2D5BEE,  // (the second two for Muscle)
                               0x88A1C008, 0x8C4855C6};  // not lent but reworded: "Reached level ~1~/~2~!" of strength, "Time to rest and recover" (rewordTick)
constexpr size_t kReachedEach = 160;
char* g_reached = nullptr;  // "Reached level N/10!" for N 0..11, then the same of 11; never freed
const uint8_t kSigRow[15] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x78, 0x28};
constexpr size_t kRowPatch = 13;  // up to the jump, which needs the flags: kept on the way back
uint8_t* g_rowTramp = nullptr;
bool g_rowHooked = false;
volatile LONG g_inRow = 0;
char* g_rowNames = nullptr;                 // the stages' names, 32 bytes each, in memory that is never freed
const char* g_lentWords[6] = {};            // the game's words of the borrowed labels
std::atomic<bool> g_lentOut[4];
std::atomic<int> g_rowsMade{0};
bool rowWordsWork(int w, const char* want) {  // with the text lock held
    __try {
        uint64_t sel = 0xFFFFFFFF00000000ull;
        TextEntry* e = g_txt.find(&sel, kLent[w], true, nullptr);
        if (!e || !e->vtable || e->vtable[1] != g_txt.getWords || !e->words) return false;
        const bool ours = g_rowNames && e->words >= g_rowNames && e->words < g_rowNames + (kAllStages + kLevels) * 32 || g_reached && e->words >= g_reached && e->words < g_reached + 24 * kReachedEach;
        if (!ours) g_lentWords[w] = e->words;
        const char* to = want ? want : g_lentWords[w];
        if (!to) return false;
        *reinterpret_cast<const char* volatile*>(&e->words) = to;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool rowWords(int w, const char* want) {
    bool locked = false, ok = false;
    __try {
        g_txt.lock(g_txt.lockObj);
        locked = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (!locked) return false;
    ok = rowWordsWork(w, want);
    __try {
        g_txt.unlock(g_txt.lockObj);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}
void rowField(uintptr_t ctx) {
    uintptr_t args = 0, field = 0;
    uint32_t label = 0;
    if (g_pageWho.load() < 0 || !rd(ctx, args) || !rd(args, field) || !rd(field - 16, label) || (label != kBodyFatLabel && label != kMuscleLabel)) return;
    if (label == kMuscleLabel) {
        const int w = g_pageWho.load(), mus = w >= 0 ? textLevel(w) : 0;
        if (!g_namesOn || !g_enabled || mus <= 0 || g_txt.state <= 0 || !g_rowNames) return;
        char* const name = g_rowNames + (kAllStages + mus) * 32;
        if (!name[0]) snprintf(name, 32, "%s", levelName(mus).c_str());
        if (!rowWords(2 + w, name)) return;
        g_lentOut[2 + w] = true;
        recPut(field, kLent[2 + w]);
        return;
    }
    const int w = g_pageWho.exchange(-1);
    const int stage = w >= 0 ? stageOf(w) : -1;
    if (!g_namesOn || !g_enabled || stage < 0 || stage >= kAllStages || g_txt.state <= 0 || !g_rowNames) return;
    if (!rowWords(w, g_rowNames + stage * 32)) return;
    g_lentOut[w] = true;
    recPut(field, kLent[w]);
    g_rowsMade.fetch_add(1);
}
void __fastcall hookRowField(uintptr_t ctx) {
    InHook in(g_inRow);
    rowField(ctx);
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(g_rowTramp)(ctx);
}
bool hookRow() {
    if (g_rowHooked) return true;
    uint8_t* tgt = reinterpret_cast<uint8_t*>(g_base + kRowField);
    const bool chain = !sigOk(kRowField, kSigRow, sizeof kSigRow);
    if (chain) {
        uint8_t cur[16] = {};
        if (!peek(uintptr_t(tgt), cur, sizeof kSigRow) || cur[0] != 0xE9 || memcmp(cur + 5, kSigRow + 5, sizeof kSigRow - 5) != 0) return false;
    }
    if (!g_rowNames) {
        char* n = static_cast<char*>(VirtualAlloc(nullptr, (kAllStages + kLevels) * 32, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!n) return false;
        for (int i = 0; i < kAllStages; ++i) snprintf(n + i * 32, 32, "%s", kStageName[i]);
        g_rowNames = n;
    }
    if (chain) {
        if (!chainIn(tgt, kSigRow, sizeof kSigRow, reinterpret_cast<void*>(&hookRowField), g_rowTramp, g_rowChain)) return false;
        logf("pause menu: another mod's hook is there (VISE?): ours goes in front of it");
        return g_rowHooked = true;
    }
    if (!g_rowTramp) {
        g_rowTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!g_rowTramp) return false;
        memcpy(g_rowTramp, kSigRow, kRowPatch);
        const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
        memcpy(g_rowTramp + kRowPatch, jmp, 6);
        const uintptr_t back = uintptr_t(tgt + kRowPatch);
        memcpy(g_rowTramp + kRowPatch + 6, &back, 8);
        FlushInstructionCache(GetCurrentProcess(), g_rowTramp, 64);
    }
    uint8_t patch[kRowPatch] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0, 0x90};  // mov rax, hook; jmp rax
    const uintptr_t to = reinterpret_cast<uintptr_t>(&hookRowField);
    memcpy(patch + 2, &to, 8);
    for (int i = 0; i < 5 && !g_rowHooked; ++i) g_rowHooked = patchQuiet(tgt, patch, kRowPatch);
    return g_rowHooked;
}
void unhookRow() {
    if (g_rowHooked) {
        if (g_rowChain.at) g_rowHooked = !chainOut(g_rowChain);
        else for (int i = 0; i < 200 && g_rowHooked; ++i) g_rowHooked = !patchQuiet(reinterpret_cast<uint8_t*>(g_base + kRowField), kSigRow, kRowPatch);
        if (g_rowHooked || !waitOut(g_inRow)) pinModule("the row hook is still in use");  // (the trampoline is never freed)
    }
    for (int w = 0; w < 4; ++w)
        if (g_lentOut[w].exchange(false)) rowWords(w, nullptr);
}
// The popup after a workout. Its words are read as it is shown, its numbers come with it: so the label gets the words for the next level
// to be reached, numbers and all, and keeps them for a while after a level came. Where the game doesn't raise the level itself (with fat,
// Jason, before the mission) the last set of a ring brings "Time to rest and recover" instead: while that set is under way it says the level.
void rewordTick(int who) {
    static int shown = -1, wasNow = 0;
    static double heldTo = 0, at = 0;
    static bool rest = false, out = false;
    const bool on = g_namesOn && g_enabled && who >= 0 && g_levelNow.load() > 0 && g_txt.state > 0;
    if (!on) {
        if (out) rowWords(4, nullptr), rowWords(5, nullptr), out = rest = false, shown = -1;
        return;
    }
    const int now = g_levelNow.load(), top = g_levelTop.load();
    if (now != wasNow) {
        if (now == wasNow + 1) heldTo = g_now + 25.0;
        wasNow = now;
    }
    if (g_now < heldTo) return;
    uint32_t f[8] = {};
    const bool last = g_muscleOn && now >= 4 && now < top && recOk(who, f) && recRead(g_rec[who].S, f, 8, nullptr) && f[5] >= 3 && f[7] == 2 && f[6] > 0;
    // At the last level the game may still give Lucia its own fifth level, which is undone: the popup says what it does at any other top then.
    const int next = now >= top ? 0 : now + 1 + (top > kMuscleStages - 1 ? 12 : 0);
    if (next == shown && last == rest && g_now < at) return;
    at = g_now + 2.0;
    if (!g_reached) {
        if (!g_lentWords[4] && !rowWords(4, nullptr)) return;
        const std::string t = g_lentWords[4] ? g_lentWords[4] : "";
        const size_t a = t.find("~1~"), b = t.find("~2~");
        char* w = a == std::string::npos || b == std::string::npos || t.size() > 120 ? nullptr : static_cast<char*>(VirtualAlloc(nullptr, 24 * kReachedEach, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!w) { at = g_now + 60.0; return; }
        for (int i = 0; i < 24; ++i) {
            std::string x = t;
            const std::string n[2] = {std::to_string(i % 12), std::to_string(i < 12 ? kMuscleStages - 1 : kMuscleStages)};
            if (a < b) x.replace(b, 3, n[1]), x.replace(a, 3, n[0]);
            else x.replace(a, 3, n[0]), x.replace(b, 3, n[1]);
            snprintf(w + i * kReachedEach, kReachedEach, "%s", x.c_str());
        }
        if (!g_lentWords[5]) rowWords(5, nullptr);
        if (g_lentWords[5] && strlen(g_lentWords[5]) < kReachedEach) snprintf(w, kReachedEach, "%s", g_lentWords[5]);  // (no level 0 is ever reached)
        else snprintf(w, kReachedEach, "%s", w + 23 * kReachedEach);
        g_reached = w;
        logf("workout popup: \"%s\" says our levels, \"%s\" at the last one", t.c_str(), w);
    }
    const char* const words = g_reached + next * kReachedEach;
    if (rowWords(4, words)) shown = next, out = true;
    if (last != rest || last) if (rowWords(5, last ? words : nullptr)) rest = last, out = true;
}
void rewordOff() {
    if (g_txt.state > 0 && g_reached) rowWords(4, nullptr), rowWords(5, nullptr);
}
void rowTick() {  // the borrowed labels back, once the scripts have run on for a while after the page was built
    static int said = 0;
    static double since = -1;
    if (const int n = g_rowsMade.load(); n != said) {
        logf("pause menu: Body Fat shows the stage (%d rows so far)", n);
        said = n, since = g_now;
    }
    if (since < 0 || g_now - since < 5.0) return;  // (the Muscle row is made with Body Fat's)
    since = -1;
    for (int w = 0; w < 4; ++w)
        if (g_lentOut[w].exchange(false)) rowWords(w, nullptr);
}

// ============================================================================================
//  Tick
// ============================================================================================
// ============================================================================================
//  Clothes: the body's shape on them a little larger, and the shoulder width
// ============================================================================================
// The shape moves bones: the body's skin hangs on the body's own (BM_*), clothes on bones of their own around it
// (GM_U01_C_Spine1_CF ..), each placed from a skeleton bone. Both get the shape from the same controls. The pose routine
// (game+4DA5740) puts every bone's place in from the frame, else its rest place, from the skeleton's part list
// (+0x14 count, +0x18 parts; a part: +0x28 bones of 0x50 bytes {rotation, place +0x10, name hash +0x1C, scale +0x20,
// name +0x30}, +0x6C their count). So place - rest place is what the shape does to a garment bone, and a garment's size adds
// its share of that once more: the same shape, times 1.00 to 1.10, on clothes only. What a garment hangs on the body's
// own bones (tight tops, some shorts) can't be told apart from the skin and stays as it is.
// Shoulder width (fit.shoulder_w) moves the upper arms out along the clavicle line: Kerosene's method (bodyshape.cpp
// 0.10.0, credits there), as are the hook and the skeleton's reading. Both only from Chubby 1 on.
namespace cfit {
constexpr uint32_t kBoneIndex = 0x000746E0, kSkelUpdate = 0x04DA4DB0, kSkelPose = 0x04DA5740;
const uint8_t kSigBoneIndex[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x38};
const uint8_t kSigSkelUpdate[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x8B, 0x81, 0xD4, 0x01, 0x00, 0x00, 0x85, 0xC0, 0x7E, 0x4A};
const uint8_t kSigPose[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x28, 0x01, 0x00, 0x00};
constexpr size_t kPatch = sizeof kSigPose;
constexpr uint64_t kMagic = 0x3154494653544757ull;  // "WGTSFIT1"
// Garment bones known by name (Kerosene's list), for a part whose names can't be read.
const char* const kKnownBones[] = {
    "gm_bra_c_spine4_c", "gm_bra_l_breast01_c", "gm_bra_l_breast02_c", "gm_bra_l_breast02_i", "gm_bra_l_breast02_o",
    "gm_bra_l_breast03_c", "gm_bra_l_breast03_i", "gm_bra_l_breast03_o", "gm_bra_l_breast04_c", "gm_bra_l_breast04_i",
    "gm_bra_l_strap01_c", "gm_bra_r_breast01_c", "gm_bra_r_breast02_c", "gm_bra_r_breast02_i", "gm_bra_r_breast02_o",
    "gm_bra_r_breast03_c", "gm_bra_r_breast03_i", "gm_bra_r_breast03_o", "gm_bra_r_breast04_c", "gm_bra_r_breast04_i",
    "gm_bra_r_strap01_c", "gm_l01_c_pelvis_cb", "gm_l01_c_pelvis_cf", "gm_l01_c_pelvis_cm", "gm_l01_c_pelvis_l",
    "gm_l01_c_pelvis_lb", "gm_l01_c_pelvis_lf", "gm_l01_c_pelvis_r", "gm_l01_c_pelvis_rb", "gm_l01_c_pelvis_rf",
    "gm_l01_c_spine0_cb", "gm_l01_c_spine0_cf", "gm_l01_c_spine0_l", "gm_l01_c_spine0_lb", "gm_l01_c_spine0_lf",
    "gm_l01_c_spine0_r", "gm_l01_c_spine0_rb", "gm_l01_c_spine0_rf", "gm_l01_c_spine1_cb", "gm_l01_c_spine1_cf",
    "gm_l01_c_spine1_l", "gm_l01_c_spine1_lb", "gm_l01_c_spine1_lf", "gm_l01_c_spine1_r", "gm_l01_c_spine1_rb",
    "gm_l01_c_spine1_rf", "gm_l01_l_knee_cb", "gm_l01_l_knee_cf", "gm_l01_l_knee_i", "gm_l01_l_knee_o",
    "gm_l01_l_thigh01_cb", "gm_l01_l_thigh01_cf", "gm_l01_l_thigh01_i", "gm_l01_l_thigh01_o", "gm_l01_l_thigh02_cb",
    "gm_l01_l_thigh02_cf", "gm_l01_l_thigh02_i", "gm_l01_l_thigh02_o", "gm_l01_l_thighbutt_cb", "gm_l01_r_knee_cb",
    "gm_l01_r_knee_cf", "gm_l01_r_knee_i", "gm_l01_r_knee_o", "gm_l01_r_thigh01_cb", "gm_l01_r_thigh01_cf",
    "gm_l01_r_thigh01_i", "gm_l01_r_thigh01_o", "gm_l01_r_thigh02_cb", "gm_l01_r_thigh02_cf", "gm_l01_r_thigh02_i",
    "gm_l01_r_thigh02_o", "gm_l01_r_thighbutt_cb", "gm_u01_c_neck1_cb", "gm_u01_c_neck1_cf", "gm_u01_c_neck1_lb",
    "gm_u01_c_neck1_lf", "gm_u01_c_neck1_rb", "gm_u01_c_neck1_rf", "gm_u01_c_pelvis_cb", "gm_u01_c_pelvis_cf",
    "gm_u01_c_pelvis_l", "gm_u01_c_pelvis_lb", "gm_u01_c_pelvis_lf", "gm_u01_c_pelvis_r", "gm_u01_c_pelvis_rb",
    "gm_u01_c_pelvis_rf", "gm_u01_c_spine0_cb", "gm_u01_c_spine0_cf", "gm_u01_c_spine0_l", "gm_u01_c_spine0_lb",
    "gm_u01_c_spine0_lf", "gm_u01_c_spine0_r", "gm_u01_c_spine0_rb", "gm_u01_c_spine0_rf", "gm_u01_c_spine1_cb",
    "gm_u01_c_spine1_cf", "gm_u01_c_spine1_l", "gm_u01_c_spine1_lb", "gm_u01_c_spine1_lf", "gm_u01_c_spine1_r",
    "gm_u01_c_spine1_rb", "gm_u01_c_spine1_rf", "gm_u01_c_spine3_cb", "gm_u01_c_spine3_cf", "gm_u01_c_spine3_l",
    "gm_u01_c_spine3_lb", "gm_u01_c_spine3_lf", "gm_u01_c_spine3_r", "gm_u01_c_spine3_rb", "gm_u01_c_spine3_rf",
    "gm_u01_c_spine4_cb", "gm_u01_c_spine4_cf", "gm_u01_c_spine4_lb", "gm_u01_c_spine4_lf", "gm_u01_c_spine4_rb",
    "gm_u01_c_spine4_rf", "gm_u01_c_spine5_cb", "gm_u01_c_spine5_cf", "gm_u01_c_spine5_lb", "gm_u01_c_spine5_lf",
    "gm_u01_c_spine5_rb", "gm_u01_c_spine5_rf", "gm_u01_c_thigh01_cb", "gm_u01_c_thigh01_cf", "gm_u01_c_trap",
    "gm_u01_l_armpit", "gm_u01_l_delt_b", "gm_u01_l_delt_f", "gm_u01_l_delt_o", "gm_u01_l_thigh01_cb",
    "gm_u01_l_thigh01_cf", "gm_u01_l_thigh01_o", "gm_u01_l_trap", "gm_u01_r_armpit", "gm_u01_r_delt_b",
    "gm_u01_r_delt_f", "gm_u01_r_delt_o", "gm_u01_r_thigh01_cb", "gm_u01_r_thigh01_cf", "gm_u01_r_thigh01_o",
    "gm_u01_r_trap",
};

// ---- the hook: a stub in its own page, never freed (an Insert reload finds it again through the environment) ----
struct Hook {
    uint64_t magic, target;
    void* volatile cb;          // void (*)(uintptr_t skeleton), or null
    volatile LONG busy;         // threads inside the callback
    uint32_t installed;
    uint64_t tramp;             // address of trampCode (for the stub's indirect call)
    RUNTIME_FUNCTION rf;
    uint8_t unwind[12];
    uint8_t stub[0x60];
    uint8_t trampCode[0x40];
};
constexpr const char* kEnv = "WEIGHTSTAGES_POSE_HOOK";
Hook* g_hook = nullptr;
std::string g_why;              // why the fit can't run ("" when it can or wasn't tried)
int g_tries = 0;
double g_retryAt = 0;
std::atomic<bool> g_fault{false};

bool readable(uintptr_t a, size_t n) {
    if (a < 0x10000 || !n) return false;
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(a), &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    return a + n <= reinterpret_cast<uintptr_t>(mi.BaseAddress) + mi.RegionSize;
}
bool inImage(uintptr_t a) { return a >= g_base && a < g_base + kImageSize; }
void emit(uint8_t*& p, std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; }
void rel32(uint8_t*& p, const volatile void* target) {
    const int32_t r = int32_t(reinterpret_cast<intptr_t>(const_cast<void*>(target)) - reinterpret_cast<intptr_t>(p + 4));
    memcpy(p, &r, 4);
    p += 4;
}
// push rbx; push rsi; sub rsp,28h; mov rbx,rcx; call [tramp] (the routine's first bytes, then on into it); mov rsi,rax;
// lock inc [busy]; mov rax,[cb]; if rax: mov rcx,rbx; call rax; lock dec [busy]; mov rax,rsi; return.
void build(Hook* h, uintptr_t target, size_t patch = kPatch) {
    memset(h, 0, sizeof *h);
    h->magic = kMagic;
    h->target = target;
    uint8_t* t = h->trampCode;
    memcpy(t, reinterpret_cast<const void*>(target), patch);
    t += patch;
    emit(t, {0xFF, 0x25, 0, 0, 0, 0});
    const uint64_t back = target + patch;
    memcpy(t, &back, 8);
    h->tramp = reinterpret_cast<uint64_t>(h->trampCode);
    uint8_t* p = h->stub;
    emit(p, {0x53, 0x56, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCB, 0xFF, 0x15});
    rel32(p, &h->tramp);
    emit(p, {0x48, 0x89, 0xC6, 0xF0, 0xFF, 0x05});
    rel32(p, &h->busy);
    emit(p, {0x48, 0x8B, 0x05});
    rel32(p, &h->cb);
    emit(p, {0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x89, 0xD9, 0xFF, 0xD0, 0xF0, 0xFF, 0x0D});
    rel32(p, &h->busy);
    emit(p, {0x48, 0x89, 0xF0, 0x48, 0x83, 0xC4, 0x28, 0x5E, 0x5B, 0xC3});
    const uint8_t uw[12] = {0x01, 0x06, 0x03, 0x00, 0x06, 0x42, 0x02, 0x60, 0x01, 0x30, 0x00, 0x00};  // push rbx, push rsi, sub 28h
    memcpy(h->unwind, uw, sizeof uw);
    const auto base = reinterpret_cast<uintptr_t>(h);
    h->rf.BeginAddress = DWORD(reinterpret_cast<uintptr_t>(h->stub) - base);
    h->rf.EndAddress = DWORD(reinterpret_cast<uintptr_t>(p) - base);
    h->rf.UnwindData = DWORD(reinterpret_cast<uintptr_t>(h->unwind) - base);
}
void jumpBytes(const Hook* h, uint8_t* out, size_t patch = kPatch) {
    memset(out, 0x90, patch);
    out[0] = 0xFF, out[1] = 0x25;  // jmp [rip+0]: displacement 0, the address right after
    out[2] = out[3] = out[4] = out[5] = 0;
    const uint64_t to = reinterpret_cast<uint64_t>(h->stub);
    memcpy(out + 6, &to, 8);
}
Hook* findHook() {
    char v[40] = {};
    if (!GetEnvironmentVariableA(kEnv, v, sizeof v)) return nullptr;
    const auto a = uintptr_t(_strtoui64(v, nullptr, 16));
    uint64_t m[2] = {};
    if (!readable(a, sizeof(Hook)) || !peek(a, m, sizeof m) || m[0] != kMagic || m[1] != g_base + kSkelPose) return nullptr;
    return reinterpret_cast<Hook*>(a);
}
void poseCb(uintptr_t skel);
void installCopies();
// "" when the hook is in place (or now put there), else why not.
std::string install() {
    if (!sigOk(kBoneIndex, kSigBoneIndex, sizeof kSigBoneIndex) || !sigOk(kSkelUpdate, kSigSkelUpdate, sizeof kSigSkelUpdate))
        return "the game's skeleton routines aren't where 1.0.2.1 has them";
    const uintptr_t target = g_base + kSkelPose;
    if (!g_hook) g_hook = findHook();
    uint8_t jmp[kPatch];
    if (g_hook && g_hook->installed) {
        uint8_t now[kPatch] = {};
        jumpBytes(g_hook, jmp);
        if (!peek(target, now, kPatch) || memcmp(now, jmp, kPatch) != 0) return "the game's pose routine was changed by something else";
    } else {
        if (!sigOk(kSkelPose, kSigPose, kPatch)) return "the game's pose routine is hooked by another mod (Kerosene's face/fit/bounce?)";
        if (!g_hook) {
            auto* h = static_cast<Hook*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!h) return "no memory for the stub";
            build(h, target);
            FlushInstructionCache(GetCurrentProcess(), h, 0x1000);
            RtlAddFunctionTable(&h->rf, 1, reinterpret_cast<DWORD64>(h));
            char v[40];
            snprintf(v, sizeof v, "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
            SetEnvironmentVariableA(kEnv, v);
            g_hook = h;
        }
        jumpBytes(g_hook, jmp);
        bool ok = false;
        for (int i = 0; i < 20 && !ok; ++i) ok = patchQuiet(reinterpret_cast<uint8_t*>(target), jmp, kPatch);
        if (!ok) return "a game thread stayed inside the pose routine";
        g_hook->installed = 1;
        logf("clothes: pose hook in place (stub %p)", static_cast<void*>(g_hook->stub));
    }
    InterlockedExchangePointer(&g_hook->cb, reinterpret_cast<void*>(&poseCb));
    installCopies();
    return "";
}
// ---- the pose's copies: the pose job (which frame, map and owner a skeleton has) and the job that copies frames ------
// Simulated cloth (the loose part of sleeves, hems) works from copies of the frame, not from the skeleton: with the arms
// moved only in the pose, a shirt's lower sleeves stayed where they were. Sites and layouts from Kerosene (bodyshape.cpp,
// standing height): pose job +28 frame, +30 skeleton, +38 map, +40 owner; copy job +28 to, +30 from, +40 plain copy, +50
// floats' bytes, +58 owner. A copy gets the arms' new place where it holds exactly their rest places.
struct Site { const char* env; uint32_t rva; size_t n; uint8_t sig[16]; Hook* h; };
Site g_poseJob = {"WEIGHTSTAGES_POSEJOB_HOOK", 0x048AB3F0, 15, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x41, 0x40}, nullptr};
Site g_copyJob = {"WEIGHTSTAGES_COPYJOB_HOOK", 0x048ADB00, 16, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x38}, nullptr};
void poseJobCb(uintptr_t job);
void copyJobCb(uintptr_t job);
std::string g_copyWhy;  // why the copies can't be had ("" when they can)
bool g_copyTried = false;
std::string installSite(Site& s, void (*cb)(uintptr_t)) {
    const uintptr_t target = g_base + s.rva;
    uint8_t jmp[24], now[24] = {};
    if (!s.h) {  // from before an Insert reload
        char v[40] = {};
        uint64_t m[2] = {};
        if (GetEnvironmentVariableA(s.env, v, sizeof v)) {
            const auto a = uintptr_t(_strtoui64(v, nullptr, 16));
            if (readable(a, sizeof(Hook)) && peek(a, m, sizeof m) && m[0] == kMagic && m[1] == target) s.h = reinterpret_cast<Hook*>(a);
        }
    }
    if (!peek(target, now, s.n)) return "unreadable";
    if (s.h && s.h->installed) {
        jumpBytes(s.h, jmp, s.n);
        if (memcmp(now, jmp, s.n) != 0) return "changed by something else";
    } else {
        if (memcmp(now, s.sig, s.n) != 0) return "not where 1.0.2.1 has it, or hooked by another mod";
        if (!s.h) {
            auto* h = static_cast<Hook*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!h) return "no memory for the stub";
            build(h, target, s.n);
            FlushInstructionCache(GetCurrentProcess(), h, 0x1000);
            RtlAddFunctionTable(&h->rf, 1, reinterpret_cast<DWORD64>(h));
            char v[40];
            snprintf(v, sizeof v, "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
            SetEnvironmentVariableA(s.env, v);
            s.h = h;
        }
        jumpBytes(s.h, jmp, s.n);
        bool ok = false;
        for (int i = 0; i < 20 && !ok; ++i) ok = patchQuiet(reinterpret_cast<uint8_t*>(target), jmp, s.n);
        if (!ok) return "a game thread stayed inside it";
        s.h->installed = 1;
    }
    InterlockedExchangePointer(&s.h->cb, reinterpret_cast<void*>(cb));
    return "";
}
void installCopies() {
    if (g_copyTried) return;
    g_copyTried = true;
    g_copyWhy = installSite(g_poseJob, &poseJobCb);
    if (g_copyWhy.empty()) g_copyWhy = installSite(g_copyJob, &copyJobCb);
    logf("clothes: the pose's copies %s%s", g_copyWhy.empty() ? "hooked (loose sleeves)" : "can't be had: ", g_copyWhy.c_str());
}
void detachSite(Site& s) {
    if (!s.h) return;
    InterlockedExchangePointer(&s.h->cb, nullptr);
    if (!waitOut(s.h->busy)) pinModule("a pose's copy is still being worked on");
}

void detach() {
    detachSite(g_copyJob);
    detachSite(g_poseJob);
    g_copyTried = false;
    if (!g_hook) return;
    InterlockedExchangePointer(&g_hook->cb, nullptr);
    if (!waitOut(g_hook->busy)) pinModule("a pose is still being worked on");
}

// ---- the skeleton (Kerosene's reading): +0 pose buffer (48 bytes a slot: rotation, translation, scale; n locals,
// then the root and the object-space ones, then the bone -> slot table), +0x1D0 rig bones, +0x1D4 all, +0x1D8 slots ----
struct Skel { uintptr_t obj = 0, buf = 0; int n = 0; uint32_t count = 0, parts = 0; uint64_t sig = 0; };
uint64_t partsSig(const uint64_t* part, uint32_t n) {
    uint64_t h = 1469598103934665603ull ^ n;
    for (uint32_t i = 0; i < n; ++i) h = (h ^ part[i]) * 1099511628211ull;
    return h;
}
uintptr_t guardedGetter(uintptr_t fn, uintptr_t ctx) {
    __try {
        return reinterpret_cast<uintptr_t (*)(uintptr_t)>(fn)(ctx);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
bool openSkel(uintptr_t ped, Skel& s) {
    s = {};
    uintptr_t vt = 0, fn = 0;
    if (!ped || !rd(ped, vt) || !inImage(vt) || !rd(vt + 0xA8, fn) || !inImage(fn)) return false;
    const uintptr_t obj = guardedGetter(fn, ped);
    int32_t n = 0;
    uint32_t p = 0, n0 = 0;
    if (obj < 0x10000 || !rd(obj, s.buf) || !rd(obj + 0x14, p) || !rd(obj + 0x1D0, n0) || !rd(obj + 0x1D4, s.count) || !rd(obj + 0x1D8, n)) return false;
    if (n <= 0 || n > 2048 || s.count == 0 || s.count > 4096 || p == 0 || p > 48 || n0 > s.count) return false;
    s.n = n;
    if (!readable(s.buf, size_t(2 * n + 1) * 48 + size_t(s.count) * 4)) return false;
    uint64_t part[48] = {};
    if (!peek(obj + 0x18, part, p * 8)) return false;
    s.parts = p, s.sig = partsSig(part, p);
    s.obj = obj;
    return true;
}
uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
int boneIndex(uintptr_t skel, const char* name) {
    int ix = -1;
    __try {
        if (!reinterpret_cast<bool (*)(uintptr_t, uint32_t, int*)>(g_base + kBoneIndex)(skel, joaat(name), &ix)) ix = -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ix = -1;
    }
    return ix;
}
int slotOf(const Skel& s, int bone) {
    int16_t slot = -1;
    if (bone < 0 || bone >= int(s.count) || !rd(s.buf + size_t(2 * s.n + 1) * 48 + size_t(bone) * 2, slot) || slot < 0 || slot >= s.n) return -1;
    return slot;
}

// ---- sets: bound on the tick, read by the threads posing skeletons; three rotate, rebound at most every 100 ms ----
void rotate(const float* q, const float* v, float* o) {  // v turned by the rotation q (x, y, z, w)
    const float tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]), tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + q[1] * tz - q[2] * ty, o[1] = v[1] + q[3] * ty + q[2] * tx - q[0] * tz, o[2] = v[2] + q[3] * tz + q[0] * ty - q[1] * tx;
}
// d: a bone's 12 floats in the pose (rotation 0-3, place 4-6, scale 8-10). b: the game's own, l: what we wrote last.
struct Keep {
    float b[3] = {}, l[3] = {};
    bool seen = false;
    bool take(const float* d) {  // the game's value, unless it's still ours; true: a new one
        if (seen && d[0] == l[0] && d[1] == l[1] && d[2] == l[2]) return false;
        b[0] = d[0], b[1] = d[1], b[2] = d[2];
        return true;
    }
    void put(float* d, const float* v) { memcpy(d, v, 12), memcpy(l, v, 12), seen = true; }
};
struct Ent { bool arm = false, skin = false; float grow = 0, most = 0.1f;
    float follow = 0; int parent = -1, clav = -1, bone = -1;  // the share of the shoulder width it follows; its parent, the clavicle and itself (bones: their
                                                              // slots change whenever the game goes between its full and its light skeleton)
    float side = 0; int fore = -1;  // an upper arm: 1 left, -1 right; its forearm
    float t0[3] = {}, s0[3] = {}; Keep t, s; };
constexpr int kEnts = 1024;
constexpr int kSkels = 8;  // the played ped, its twins and the other character
// ---- belly physics: two damped springs per skeleton (upper and lower belly) after the method of Kerosene's bounce. The game has
// springs on the breasts and the butt only; the belly's bones just breathe. A bone of the belly takes a share of the
// springs' swing, mix: how much of it from the lower one.
struct Swing {
    uintptr_t skel = 0;
    int64_t last = 0;
    float dt = 0;
    bool on[2] = {};
    float x[2][3] = {}, v[2][3] = {}, off[2][3] = {};
    int64_t hipLast = 0;
    float hip[2] = {-90.f, -90.f};  // how far out each upper arm has to be to clear its hip, degrees (left, right), evened out
};
constexpr int kWobs = 160;
#include "hip_rings.inc"
struct Wob { int bone = -1, parent = -1; float share = 0, mix = 0; Keep t; };
// How much of it an arm gets, as the stages go: the angle is a least one, so a small one of its own would lift an arm that hangs
// closer than kArmHangs to it at once. With a share the arm goes that part of its way instead.
struct Shares { float turn = 1.f, hip = 1.f; };
struct SkelSet { float shoulder = 0, turn = 0, belly = 0, hz = 3, zeta = 0.3f; Swing* swing = nullptr; int anchor[2] = {-1, -1}, above[2] = {-1, -1}, nw = 0; Wob w[kWobs];
    Shares part;         // turn is that of the full body, this how far the stage is towards it
    float gap = kNoGap;  // arms off the hips (metres); the bones for it, each side: upper arm, forearm, hand, clavicle; and the surface: its bones, each point as they see it
    struct Side { int arm[4] = {-1, -1, -1, -1}, by[kRingBones] = {}; bool ok = false; float at[kRings][kRingPoints][kRingShares][3] = {}; } hips[2];
    const RingPoint (*ring)[kRingPoints] = nullptr;
    uintptr_t skel = 0; uint64_t sig = 0; uint32_t count = 0; int n = 0; Ent e[kEnts]; };
struct Set { bool wide = false; int ns = 0; SkelSet s[kSkels]; };
constexpr float kShrinkMost = 0.1f;        // nor one of the belly's skin further in
constexpr float kGrowMost = 0.05f;         // a garment bone is never moved further than this (metres)
Set g_sets[3];
int g_next = 0;
std::atomic<Set*> g_live{nullptr};
std::atomic<float> g_sunk{0.f};            // and a bone of its belly's skin in
std::atomic<float> g_moved{0.f};           // the furthest a garment bone of the played ped was moved, last pose (metres)

// The frame a skeleton is being posed from (the animation's values) and its bone -> value map: the game's pose job holds
// them in rsi and rdi across its call of the routine (game+48AB436); read back by unwinding out of our stub. Kerosene's
// method (hlJobFrame). False when something else called the routine.
constexpr uint32_t kPoseJobRet = 0x048AB43B;
std::atomic<int> g_inFrame{0};  // for the log: upper arms put into the frame, ever
bool jobFrame(uintptr_t skel, uintptr_t& frame, uintptr_t& map) {
    if (!g_hook) return false;
    const uintptr_t s0 = reinterpret_cast<uintptr_t>(g_hook->stub), s1 = s0 + sizeof g_hook->stub;
    CONTEXT c;
    RtlCaptureContext(&c);
    for (int i = 0; i < 10; ++i) {
        const bool inStub = c.Rip >= s0 && c.Rip < s1;
        DWORD64 base = 0, ef = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (!rf) return false;
        void* hd = nullptr;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, rf, &c, &hd, &ef, nullptr);
        if (!inStub) continue;
        if (c.Rip != g_base + kPoseJobRet || c.Rbx != skel) return false;
        frame = uintptr_t(c.Rsi), map = uintptr_t(c.Rdi);
        return frame > 0x10000 && map > 0x10000 && (frame & 15) == 0;
    }
    return false;
}
// v in place of a bone's place in the frame; only where the frame holds what the routine has just read for that bone.
// The map: 12 bytes a bone, first the place's index (in floats; the high bit: the animation has none for it).
bool putFrame(uintptr_t frame, uintptr_t map, int bone, const float* was, const float* v) {
    if (bone < 0) return false;
    const uint16_t ix = *reinterpret_cast<const uint16_t*>(map + size_t(bone) * 12);
    if ((ix & 0x8000) || (ix & 3)) return false;
    float* f = reinterpret_cast<float*>(frame + size_t(ix) * 4);
    for (int a = 0; a < 3; ++a)
        if (!(std::fabs(f[a] - was[a]) < 1e-5f)) return false;
    memcpy(f, v, 12);
    return true;
}

// A rotation of ours carries a mark in its floats' lowest bits: frames are copied on, and what is done needn't be done again in each copy.
// (What the game takes back as its own pose loses it.)
constexpr uint32_t kMark[3] = {0xA5, 0x5A, 0x3C};
bool marked(const float* v) {
    uint32_t b[3];
    memcpy(b, v, 12);
    return (b[0] & 0xFF) == kMark[0] && (b[1] & 0xFF) == kMark[1] && (b[2] & 0xFF) == kMark[2];
}
// Arms Out: a hanging arm turned away from the body, in the clavicle's space, the same for both characters: x out along the
// shoulders, z down (left; up on the right), y back. Nothing in the game does that for a fat body (the same angle on Lucia from Low to our
// Max). Not so many degrees more but never closer than an angle: the game at times takes the pose it was given back as its own
// (blended and normalised anew, so no mark survives), and 0.16.0's degrees were added to it again: the arms jumped out. What is
// done here changes neither the arm's way forward nor the elbow's bend, on which the angle depends: done twice, it's the same.
// Bent, raised or reaching arms get less and then nothing: hands that hold or touch something stay.
// q: the upper arm's rotation, f: the forearm's; true: turned.
constexpr float kDeg = 0.01745329252f, kArmHangs = 14.f, kArmFades = 50.f;  // how far out a hanging arm is by itself
float fade(float v, float full, float none) {  // 1 up to full, 0 from none on
    const float t = std::min(1.f, std::max(0.f, (none - v) / (none - full)));
    return t * t * (3.f - 2.f * t);
}
bool unit(const float* q) {
    const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    return n > 0.99f && n < 1.01f;  // (not a number: false)
}
std::atomic<int> g_turned{0};  // for the log
// hip: how far out the arm has to be to clear the hip (degrees), reached kHipEase before it touches. A least angle as well, and nothing
// added to it by nearness (0.24.0): given twice, that was 1.5 degrees more, and a frame now and then got it once. What makes the
// push soft is that the angle is evened out over time (hipAngles).
// A hand on the hip is meant to be there: the push goes as the elbow bends, sooner than Arms Out does.
constexpr float kHipEase = 1.5f, kHipBend = 35.f, kHipNoBend = 65.f;
bool turnOut(float* q, const float* f, float side, float turn, float hip, Shares part = {}) {
    if ((turn <= 0 && hip <= -90.f) || !unit(q) || !unit(f) || marked(q)) return false;
    const float ex[3] = {1.f, 0.f, 0.f};
    float d[3];
    rotate(q, ex, d);
    const float down = side * d[2];
    if (!(down > 0.05f)) return false;
    const float out = std::atan2(d[0], down) / kDeg, fwd = std::asin(std::min(1.f, std::fabs(d[1]))) / kDeg;
    const float bend = 2.f * std::acos(std::min(1.f, std::fabs(f[3]))) / kDeg;
    const float w = fade(fwd, 35.f, 75.f) * fade(bend, 45.f, 100.f);
    const float fades = (1.f - w) * kArmFades, least = std::max(out, turn > 0 && w > 0 ? out + part.turn * std::max(0.f, kArmHangs + turn / kDeg - fades - out) : -180.f);
    // The hip's angle is evened out over time and so lags behind the arm: raised to aim, the arm still got the push of the hanging
    // one for most of a second (0.27.3, issue 3). Turned about the axis it now points along, that only twisted it, and the gun
    // pointed at the ground. So it fades here as well, at once, by how far forward the arm points now (nothing pointing ahead),
    // from later on than in hipAngles. Not backwards: an arm swinging back in a walk keeps all of it, for the butt. (An arm far from
    // the hips altogether gets nothing at once anyway: hipAngles.)
    const float wh = d[1] < 0 ? fade(fwd, 50.f, 80.f) : 1.f;  // (y is back)
    const float to = hip > -90.f && wh > 0 ? std::max(least, out + part.hip * std::max(0.f, hip + kHipEase - (1.f - wh) * kArmFades - out)) : least;
    if (!(out < to - 0.01f)) return false;
    const float h = 0.5f * side * std::min(to - out, 60.f) * kDeg, sn = std::sin(h), cs = std::cos(h);
    const float r[4] = {cs * q[0] + sn * q[2], cs * q[1] + sn * q[3], cs * q[2] - sn * q[0], cs * q[3] - sn * q[1]};  // (0, sn, 0, cs) * q
    memcpy(q, r, 16);
    uint32_t b[3];
    memcpy(b, q, 12);
    for (int a = 0; a < 3; ++a) b[a] = (b[a] & ~0xFFu) | kMark[a];
    memcpy(q, b, 12);
    return true;
}
// The same in a frame, where it holds both rotations. lim: its size in bytes.
bool turnFrame(uintptr_t frame, uintptr_t map, int bone, int fore, float side, float turn, float hip, Shares part, size_t lim) {
    if (bone < 0 || fore < 0) return false;
    const uint16_t a = reinterpret_cast<const uint16_t*>(map + size_t(bone) * 12)[1], b = reinterpret_cast<const uint16_t*>(map + size_t(fore) * 12)[1];
    if (((a | b) & 0x8000) || ((a | b) & 3) || size_t(a) * 4 + 16 > lim || size_t(b) * 4 + 16 > lim) return false;
    return turnOut(reinterpret_cast<float*>(frame + size_t(a) * 4), reinterpret_cast<const float*>(frame + size_t(b) * 4), side, turn, hip, part);
}

std::atomic<float> g_swung{0.f};  // the belly's furthest swing since the last log line (metres)
std::atomic<int64_t> g_testClock{0};  // the offline test's time (microseconds); 0: the real clock
double clockNow() {
    if (const int64_t t = g_testClock.load(std::memory_order_relaxed)) return double(t) * 1e-6;
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return 1.0 / double(q.QuadPart); }();
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return double(q.QuadPart) * f;
}
constexpr float kSwingMost = 0.06f;  // metres the belly may leave its place at 100 %; nearing it, it gives less and less
// One step of a belly's springs. to: where the animation has the upper and the lower belly; hz, zeta: how fast it swings, how soon it rests.
void swingStep(Swing& w, const float to[2][3], const bool has[2], float amount, float hz, float zeta) {
    const double now = clockNow();
    const double gone = w.last ? now - double(w.last) * 1e-6 : 0;
    if (w.last && gone >= 0 && gone < 0.002) return;  // the same frame posed again: the same swing
    w.last = int64_t(now * 1e6);
    const bool fresh = gone <= 0 || gone > 0.25;       // the first time, or the game stood still
    // The pose comes earlier in one frame and later in the next: evened out, or that alone would shake it.
    const float g = std::min(float(gone), 1.f / 15);
    w.dt = fresh ? 0.f : w.dt <= 0 || g > 2.f * w.dt || g < 0.5f * w.dt ? g : w.dt + (g - w.dt) * 0.2f;
    for (int i = 0; i < 2; ++i) {
        float* x = w.x[i];
        float* v = w.v[i];
        const float* p = to[i];
        const float d2 = (x[0] - p[0]) * (x[0] - p[0]) + (x[1] - p[1]) * (x[1] - p[1]) + (x[2] - p[2]) * (x[2] - p[2]);
        if (!has[i] || !std::isfinite(p[0] + p[1] + p[2])) {
            w.on[i] = false;
            for (float& o : w.off[i]) o = 0;
            continue;
        }
        if (fresh || !w.on[i] || !(d2 < 0.09f)) {  // (another pose altogether: from rest)
            for (int a = 0; a < 3; ++a) x[a] = p[a], v[a] = 0;
            w.on[i] = true;
        }
        const float om = 6.2831853f * hz * (i == 0 ? 1.2f : 1.f), k = om * om, c = 2.f * zeta * om;  // the upper belly is tighter
        const int steps = std::max(1, int(std::ceil(w.dt * 240.f)));
        const float h = w.dt / steps;
        for (int n = 0; n < steps && h > 0; ++n)
            for (int a = 0; a < 3; ++a) v[a] += (k * (p[a] - x[a]) - c * v[a]) * h, x[a] += v[a] * h;
        // Limited first, then the stage's share of it: the other way round a tenth of a run's swing was still half of the most.
        float o[3] = {x[0] - p[0], x[1] - p[1], x[2] - p[2]};
        const float len = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
        if (!std::isfinite(len)) { w.on[i] = false, o[0] = o[1] = o[2] = 0; }
        const float less = len > 1e-6f && std::isfinite(len) ? kSwingMost * std::tanh(len / kSwingMost) / len : 1.f;
        for (int a = 0; a < 3; ++a) w.off[i][a] = o[a] * less * amount;
    }
}

// How far out each upper arm has to be for the arm to clear hip, butt and thigh now, from the bones' places the routine has just made: in
// the clavicle's space, from the shoulder. The body's surface (kRing) is cut where the arm is, front to back, and the angle to the cut
// compared with the arm's own at the same distance. The upper arm's angle itself doesn't come into it, so an arm already pushed gives the same.
constexpr float kForeThick = 0.042f, kWristThick = 0.025f;  // half of the forearm below the elbow; half of the wrist, and of the hand (metres)
// An arm whose elbow, forearm and hand are all this much further from hip, butt and thigh than the push would keep them (metres) is far
// from them: as when aiming. Its push is dropped at once, not eased off, and nothing is done to it until it comes near again.
constexpr float kHipFar = 0.12f;
template <class At> void hipAngles(const SkelSet& k, const float* obj, At slotNow, Swing& w) {
    const double now = clockNow(), gone = w.hipLast ? now - double(w.hipLast) * 1e-6 : 1;
    if (gone >= 0 && gone < 0.002) return;
    w.hipLast = int64_t(now * 1e6);
    for (int s = 0; s < 2; ++s) {
        const SkelSet::Side& h = k.hips[s];
        const float g = s == 0 ? 1.f : -1.f;
        float want = -90.f;
        bool away = false;
        int at[4], by[kRingBones];
        bool ok = h.ok && k.ring;
        for (int i = 0; i < 4 && ok; ++i) at[i] = slotNow(h.arm[i]), ok = at[i] >= 0;
        for (int i = 0; i < kRingBones && ok; ++i) by[i] = h.by[i] < 0 ? -1 : slotNow(h.by[i]), ok = h.by[i] < 0 || by[i] >= 0;
        if (!ok && h.ok && gone <= 0.25) continue;  // (the light skeleton, far off: as it was)
        if (ok) {
            const float* S = obj + size_t(at[0]) * 12 + 4;
            const float* c = obj + size_t(at[3]) * 12;
            const float back[4] = {-c[0], -c[1], -c[2], c[3]};
            auto seen = [&](const float* p, float* v) { const float d[3] = {p[0] - S[0], p[1] - S[1], p[2] - S[2]}; rotate(back, d, v); };
            auto far_ = [](const float* v) { return std::sqrt(v[0] * v[0] + v[2] * v[2]); };
            auto angle = [&](const float* v) { return std::atan2(v[0], g * v[2]) / kDeg; };
            float E[3], H[3], P[kRings][kRingPoints][3];
            seen(obj + size_t(at[1]) * 12 + 4, E), seen(obj + size_t(at[2]) * 12 + 4, H);
            for (int r = 0; r < kRings; ++r)
                for (int i = 0; i < kRingPoints; ++i) {
                    float p[3] = {};
                    for (int b = 0; b < kRingShares; ++b) {
                        const auto& a = k.ring[r][i].by[b];
                        if (!a.share) continue;
                        const float* o = obj + size_t(by[a.bone]) * 12;
                        const float v[3] = {h.at[r][i][b][0] * o[8], h.at[r][i][b][1] * o[9], h.at[r][i][b][2] * o[10]};
                        float q[3];
                        rotate(o, v, q);
                        for (int x = 0; x < 3; ++x) p[x] += (q[x] + o[4 + x]) * a.share * 0.01f;
                    }
                    seen(p, P[r][i]);
                }
            const float up = angle(E), lu = std::sqrt(E[0] * E[0] + E[1] * E[1] + E[2] * E[2]), D[3] = {H[0] - E[0], H[1] - E[1], H[2] - E[2]}, lf = std::sqrt(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
            const bool arm = lu > 0.05f && lf > 0.05f;
            if (arm) {  // the nearest the elbow, the forearm and the hand come to the surface
                float near2 = 1e9f;
                for (int j = -1; j < 8; ++j) {
                    const float t = j < 0 ? 0.f : 0.1f + j * 0.18f, A[3] = {E[0] + D[0] * t, E[1] + D[1] * t, E[2] + D[2] * t};
                    for (int r = 0; r < kRings; ++r)
                        for (int i = 0; i < kRingPoints; ++i) {
                            const float* p = P[r][i];
                            near2 = std::min(near2, (A[0] - p[0]) * (A[0] - p[0]) + (A[1] - p[1]) * (A[1] - p[1]) + (A[2] - p[2]) * (A[2] - p[2]));
                        }
                }
                away = std::isfinite(near2) && std::sqrt(near2) > kForeThick + std::max(0.f, k.gap) + kHipFar;
            }
            const float bend = arm ? std::acos(std::min(1.f, std::max(-1.f, (E[0] * D[0] + E[1] * D[1] + E[2] * D[2]) / (lu * lf)))) / kDeg : 0, fwd = arm ? std::asin(std::min(1.f, std::fabs(E[1]) / lu)) / kDeg : 0;
            for (int j = 0; j < 8 && arm && !away; ++j) {  // along the forearm and the hand, to the fingers
                const float t = 0.1f + j * 0.18f, A[3] = {E[0] + D[0] * t, E[1] + D[1] * t, E[2] + D[2] * t}, r = far_(A);
                if (!(r > 0.1f)) continue;
                const float own = angle(A) - up, thick = kForeThick + (kWristThick - kForeThick) * std::min(1.f, t);
                float side = 0, most = -90.f;  // where the side of the body is, front to back; what this place of the arm needs
                bool met = false;
                for (int n = -2; n <= 2; ++n) {  // the arm is thick: what's a little before and behind it counts as well, less
                    const float dy = n * 0.4f * thick, y = A[1] + dy, clear = std::sqrt(thick * thick - dy * dy) + k.gap;
                    float was[3] = {};
                    bool had = false;
                    for (int l = 0; l < kRings; ++l) {
                        float cut[3] = {-10.f, y, 0};
                        for (int i = 0; i + 1 < kRingPoints; ++i) {
                            const float *a = P[l][i], *b = P[l][i + 1], d = b[1] - a[1];
                            if ((a[1] - y) * (b[1] - y) > 0) continue;
                            const float m = std::fabs(d) > 1e-5f ? (y - a[1]) / d : 0.f, x = a[0] + (b[0] - a[0]) * m;
                            if (x > cut[0]) cut[0] = x, cut[2] = a[2] + (b[2] - a[2]) * m;
                        }
                        if (cut[0] < -9.f) { had = false; continue; }  // the body doesn't reach there
                        if (had) {
                            const float r0 = far_(was), r1 = far_(cut);
                            if ((r0 - r) * (r1 - r) <= 0) {
                                const float m = std::fabs(r1 - r0) > 1e-5f ? (r - r0) / (r1 - r0) : 0.f, X[3] = {was[0] + (cut[0] - was[0]) * m, y, was[2] + (cut[2] - was[2]) * m};
                                const float a = angle(X) + std::asin(std::min(1.f, std::max(-1.f, clear / r))) / kDeg - own;
                                if (std::isfinite(a) && a > most) most = a, side = 0.5f * (P[l][3][1] + P[l - 1][3][1]), met = true;
                            }
                        }
                        memcpy(was, cut, sizeof was), had = true;
                    }
                }
                if (!met) continue;
                // Reaching far forward or back: less, then nothing. Bent: the same, for a hand before the body (held, on the belly, in a pocket)
                // sooner than for one at its side or behind it, which has no business in the butt.
                const float behind = std::min(1.f, std::max(0.f, (A[1] - side + 0.06f) / 0.06f));
                const float f = fade(fwd, 35.f, 75.f) * fade(bend, kHipBend + 35.f * behind, kHipNoBend + 45.f * behind);
                want = std::max(want, std::max(-89.f, std::min(55.f, most) - (1.f - f) * kArmFades));
            }
        }
        // out at once when a hip comes, back more slowly
        const float slow = want > w.hip[s] ? 0.08f : 0.16f;
        if (away || gone > 0.25 || gone < 0) w.hip[s] = want;
        else if (w.hip[s] < want - kArmFades) w.hip[s] = want - kArmFades;  // (from nowhere near: eased in from there)
        else w.hip[s] += std::min(140.f * float(gone), std::max(-60.f * float(gone), (want - w.hip[s]) * (1.f - std::exp(-float(gone) / slow))));  // degrees a second at most
    }
}

void pose(uintptr_t skel) {
    Set* S = g_live.load(std::memory_order_acquire);
    if (!S) return;
    SkelSet* k = nullptr;
    for (int i = 0; i < S->ns && !k; ++i)
        if (S->s[i].skel == skel) k = &S->s[i];
    if (!k) return;
    const uintptr_t buf = *reinterpret_cast<uintptr_t*>(skel);
    const int n = *reinterpret_cast<int32_t*>(skel + 0x1D8);
    const uint32_t parts = *reinterpret_cast<uint32_t*>(skel + 0x14);
    // other clothes since it was bound: the bones and rest places aren't theirs (bound again by the tick)
    if (!buf || n <= 0 || n > 2048 || *reinterpret_cast<uint32_t*>(skel + 0x1D4) != k->count || parts > 48 || partsSig(reinterpret_cast<const uint64_t*>(skel + 0x18), parts) != k->sig) return;
    // Where each bone lies now: the game goes between a full and a light skeleton (far off, out of view) many times a second
    // at times; bound by slots, everything here was left out until the tick had bound it again (the arms jumped).
    const int16_t* at = reinterpret_cast<const int16_t*>(buf + size_t(2 * n + 1) * 48);
    auto slotNow = [&](int bone) { return bone >= 0 && bone < int(k->count) && at[bone] < n ? int(at[bone]) : -1; };
    for (int i = 0; i < k->nw; ++i) {  // a bone the game hasn't posed anew: without our swing first
        Wob& w = k->w[i];
        const int slot = w.t.seen ? slotNow(w.bone) : -1;
        float* d = slot >= 0 ? reinterpret_cast<float*>(buf + size_t(slot) * 48) + 4 : nullptr;
        if (d && d[0] == w.t.l[0] && d[1] == w.t.l[1] && d[2] == w.t.l[2]) memcpy(d, w.t.b, 12);
    }
    bool wrote = false;
    float most = 0, sunk = 0;
    uintptr_t frame = 0, map = 0;
    int asked = 0;  // the frame: 1 known, -1 not to be had
    const bool hips = k->gap > kNoGap && k->swing;
    if (hips) hipAngles(*k, reinterpret_cast<const float*>(buf + size_t(n + 1) * 48), slotNow, *k->swing);
    for (int i = 0; i < k->n; ++i) {
        Ent& e = k->e[i];
        const int slot = slotNow(e.bone);
        if (slot < 0) continue;
        float* d = reinterpret_cast<float*>(buf + size_t(slot) * 48);
        if (e.arm) {
            // The upper arm further out along its own line, from its rest place (the game never moves it from there): a
            // frame that still holds ours adds nothing. It goes into the frame too: clothes that are simulated (loose
            // sleeves) are worked out from copies of the frame, and stayed at the old width inside the arms.
            if (asked == 0) asked = jobFrame(skel, frame, map) ? 1 : -1;
            if (k->turn > 0 || hips) {
                const int fore = slotNow(e.fore);
                if (fore >= 0) {
                    const float* f = reinterpret_cast<const float*>(buf + size_t(fore) * 48);
                    float q[4];
                    memcpy(q, d, 16);
                    if (turnOut(d, f, e.side, k->turn, hips ? k->swing->hip[e.side > 0 ? 0 : 1] : -90.f, k->part)) {
                        wrote = true;
                        g_turned.fetch_add(1, std::memory_order_relaxed);
                        // the frame only where it holds what the routine has just read
                        const uint16_t ix = asked > 0 ? reinterpret_cast<const uint16_t*>(map + size_t(e.bone) * 12)[1] : uint16_t(0x8000);
                        if (!(ix & 0x8003) && memcmp(reinterpret_cast<const void*>(frame + size_t(ix) * 4), q, 16) == 0)
                            memcpy(reinterpret_cast<void*>(frame + size_t(ix) * 4), d, 16);
                    }
                }
            }
            if (k->shoulder == 0) continue;
            const float* b = e.t0;
            const float al = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
            if (!std::isfinite(al) || al < 0.01f) continue;
            const float kk = 1.f + k->shoulder / al;
            const float v[3] = {b[0] * kk, b[1] * kk, b[2] * kk};
            if (asked > 0 && putFrame(frame, map, e.bone, d + 4, v)) g_inFrame.fetch_add(1, std::memory_order_relaxed);
            memcpy(d + 4, v, 12);
            wrote = true;
            continue;
        }
        e.t.take(d + 4);
        const float* b = e.t.b;
        float m[3] = {(b[0] - e.t0[0]) * e.grow, (b[1] - e.t0[1]) * e.grow, (b[2] - e.t0[2]) * e.grow};
        const float len = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        if (!std::isfinite(len)) continue;
        const float cap = e.grow < 0 ? kShrinkMost : kGrowMost;
        if (len > cap)
            for (float& x : m) x *= cap / len;
        float v[3] = {b[0] + m[0], b[1] + m[1], b[2] + m[2]};
        const int parent = e.follow > 0 && k->shoulder != 0 ? slotNow(e.parent) : -1, clav = parent >= 0 ? slotNow(e.clav) : -1;
        if (clav >= 0) {
            // along the clavicle's line (its x axis), in the parent's space; the routine has just made the object-space bones
            const float* p = reinterpret_cast<const float*>(buf + size_t(n + 1 + parent) * 48);
            const float* c = reinterpret_cast<const float*>(buf + size_t(n + 1 + clav) * 48);
            const float x[3] = {1.f, 0.f, 0.f}, back[4] = {-p[0], -p[1], -p[2], p[3]};
            float line[3], in[3];
            rotate(c, x, line), rotate(back, line, in);
            for (int a = 0; a < 3; ++a) {
                const float go = std::fabs(p[8 + a]) > 0.05f ? in[a] / p[8 + a] * k->shoulder * e.follow : 0.f;
                if (std::isfinite(go) && std::fabs(go) < 0.3f) v[a] += go;
            }
        }
        e.t.put(d + 4, v);
        if (e.skin) sunk = std::max(sunk, std::min(len, cap));
        else if (e.grow > 0) most = std::max(most, std::min(len, cap));
        e.s.take(d + 8);
        float sc[3];
        bool ok = true;
        for (int a = 0; a < 3; ++a) {
            sc[a] = e.s.b[a] + std::min(e.most, std::max(-e.most, (e.s.b[a] - e.s0[a]) * e.grow));
            ok = ok && std::isfinite(sc[a]);
        }
        if (ok) e.s.put(d + 8, sc);
        wrote = true;
    }
    if (k->belly > 0 && k->swing && k->nw) {
        // The bones above the belly's aren't moved here, so their object-space places, just made by the routine, hold.
        float to[2][3] = {};
        bool has[2] = {};
        for (int i = 0; i < 2; ++i) {
            const int a = slotNow(k->anchor[i]), up = slotNow(k->above[i]);
            if (a < 0 || up < 0) continue;
            const float* d = reinterpret_cast<const float*>(buf + size_t(a) * 48);
            const float* P = reinterpret_cast<const float*>(buf + size_t(n + 1 + up) * 48);
            const float in[3] = {d[4] * P[8], d[5] * P[9], d[6] * P[10]};
            rotate(P, in, to[i]);
            for (int c = 0; c < 3; ++c) to[i][c] += P[4 + c];
            has[i] = true;
        }
        Swing& w = *k->swing;
        swingStep(w, to, has, k->belly, k->hz, k->zeta);
        for (int i = 0; i < k->nw; ++i) {
            Wob& b = k->w[i];
            const int slot = slotNow(b.bone), up = slotNow(b.parent);
            if (slot < 0 || up < 0) continue;
            const float* P = reinterpret_cast<const float*>(buf + size_t(n + 1 + up) * 48);
            float o[3], in[3];
            for (int a = 0; a < 3; ++a) o[a] = (w.off[0][a] * (1.f - b.mix) + w.off[1][a] * b.mix) * b.share;
            const float back[4] = {-P[0], -P[1], -P[2], P[3]};
            rotate(back, o, in);
            float* d = reinterpret_cast<float*>(buf + size_t(slot) * 48) + 4;
            float v[3];
            bool ok = true;
            for (int a = 0; a < 3; ++a) v[a] = d[a] + (std::fabs(P[8 + a]) > 0.05f ? in[a] / P[8 + a] : 0.f), ok = ok && std::isfinite(v[a]) && std::fabs(v[a] - d[a]) < 0.3f;
            if (!ok) continue;
            memcpy(b.t.b, d, 12);
            b.t.put(d, v);
            wrote = true;
        }
        float far2 = 0;
        for (const float* o : {w.off[0], w.off[1]}) far2 = std::max(far2, o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
        const float now = std::sqrt(far2);
        if (now > g_swung.load(std::memory_order_relaxed)) g_swung.store(now, std::memory_order_relaxed);
    }
    if (wrote) reinterpret_cast<void (*)(uintptr_t)>(g_base + kSkelUpdate)(skel);
    if (k == &S->s[0]) g_moved.store(most, std::memory_order_relaxed), g_sunk.store(sunk, std::memory_order_relaxed);
}
void poseCb(uintptr_t skel) {
    __try {
        menuTick();
        pose(skel);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_live.store(nullptr);
        g_fault.store(true);
    }
}

// Whose copies are ours: the owner of each bound skeleton's pose jobs, with the maps they use.
struct Owner { uintptr_t owner = 0, skel = 0, map[4] = {}; int maps = 0, bone[2] = {-1, -1}, fore[2] = {-1, -1}; float rest[2][3] = {}, to[2][3] = {}, side[2] = {}, turn = 0; Shares part; const Swing* hips = nullptr; bool shared = false; };
Owner g_own[kSkels];
std::atomic_flag g_ownLock = ATOMIC_FLAG_INIT;
struct OwnLock {
    OwnLock() { while (g_ownLock.test_and_set(std::memory_order_acquire)) _mm_pause(); }
    ~OwnLock() { g_ownLock.clear(std::memory_order_release); }
};
std::atomic<int> g_copies{0}, g_sharedOwner{0};  // for the log: copies given the arms' place; owners that aren't one body's
// Those whose skeleton isn't in the list any more. The others stay: without its owner a body's next frame is copied with the
// arms as the game has them, and the shoulders' bones are worked out from that (they jumped for a frame).
void forgetOwners(const uintptr_t* keep, size_t n) {
    OwnLock lk;
    for (Owner& o : g_own) {
        bool in = false;
        for (size_t i = 0; i < n; ++i) in = in || (o.skel && keep[i] == o.skel);
        if (!in) o = Owner{};
        else o.shared = false;  // found out again if it still is
    }
}
void poseJob(uintptr_t job) {
    Set* S = g_live.load(std::memory_order_acquire);
    if (!S || !S->wide) return;
    const uintptr_t skel = *reinterpret_cast<const uintptr_t*>(job + 0x30), map = *reinterpret_cast<const uintptr_t*>(job + 0x38),
                    owner = *reinterpret_cast<const uintptr_t*>(job + 0x40);
    if (!skel || !map || !owner) return;
    const SkelSet* k = nullptr;
    for (int i = 0; i < S->ns && !k; ++i)
        if (S->s[i].skel == skel) k = &S->s[i];
    OwnLock lk;
    if (!k) {  // somebody else's: an owner of several bodies can't tell their copies apart
        for (Owner& o : g_own)
            if (o.owner == owner && !o.shared) o.shared = true, g_sharedOwner.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (k->shoulder == 0 && k->turn <= 0 && k->gap == kNoGap) {  // nothing asked for (any more): or its copies kept the angle of a fatter body, as long as another's arms were still moved
        for (Owner& x : g_own)
            if (x.skel == skel) x = Owner{};
        return;
    }
    Owner* o = nullptr;
    for (Owner& x : g_own)
        if (x.skel == skel) o = &x;
    for (Owner& x : g_own)
        if (!o && !x.skel) o = &x;
    if (!o) o = &g_own[0], *o = Owner{};
    if (o->owner != owner) *o = Owner{}, o->owner = owner, o->skel = skel;
    int arms = 0;
    o->turn = k->turn, o->part = k->part, o->hips = k->gap > kNoGap ? k->swing : nullptr;
    for (int i = 0; i < k->n && arms < 2; ++i) {
        const Ent& e = k->e[i];
        if (!e.arm) continue;
        const float al = std::sqrt(e.t0[0] * e.t0[0] + e.t0[1] * e.t0[1] + e.t0[2] * e.t0[2]);
        const float kk = al > 0.01f ? 1.f + k->shoulder / al : 1.f;
        o->bone[arms] = e.bone, o->fore[arms] = e.fore, o->side[arms] = e.side;
        for (int a = 0; a < 3; ++a) o->rest[arms][a] = e.t0[a], o->to[arms][a] = e.t0[a] * kk;
        ++arms;
    }
    if (arms < 2) o->bone[arms] = -1;
    bool known = false;
    for (int i = 0; i < o->maps; ++i) known = known || o->map[i] == map;
    if (!known) {
        if (o->maps == 4) memmove(o->map, o->map + 1, 3 * sizeof o->map[0]), o->maps = 3;
        o->map[o->maps++] = map;
    }
}
// Both arms of a frame from their rest places to the new ones, and turned out, where the frame has them already: the game copies the arms first, works the clothes' bones out into that copy, and then copies it
// on, for the cloth among others. Nothing unless both arms are there, at rest or moved. lim: the frame's size in bytes.
bool putArms(uintptr_t frame, size_t lim, const Owner& o) {
    for (int m = 0; m < o.maps; ++m) {
        float* f[2] = {};
        int rest = 0, moved = 0;
        for (int s = 0; s < 2; ++s) {
            if (o.bone[s] < 0) return false;
            const uint16_t ix = *reinterpret_cast<const uint16_t*>(o.map[m] + size_t(o.bone[s]) * 12);
            if ((ix & 0x8000) || (ix & 3) || size_t(ix) * 4 + 12 > lim) break;
            f[s] = reinterpret_cast<float*>(frame + size_t(ix) * 4);
            auto at = [&](const float* p) { return std::fabs(f[s][0] - p[0]) < 1e-5f && std::fabs(f[s][1] - p[1]) < 1e-5f && std::fabs(f[s][2] - p[2]) < 1e-5f; };
            if (at(o.rest[s])) ++rest;
            else if (at(o.to[s])) ++moved;
        }
        if (rest != 2 && moved != 2) continue;
        if (rest == 2) memcpy(f[0], o.to[0], 12), memcpy(f[1], o.to[1], 12);
        bool turned = false;
        for (int s = 0; s < 2 && (o.turn > 0 || o.hips); ++s) turned = turnFrame(frame, o.map[m], o.bone[s], o.fore[s], o.side[s], o.turn, o.hips ? o.hips->hip[o.side[s] > 0 ? 0 : 1] : -90.f, o.part, lim) || turned;
        return turned || rest == 2;
    }
    return false;
}
void copyJob(uintptr_t job) {
    Set* S = g_live.load(std::memory_order_acquire);
    if (!S || !S->wide) return;
    const uintptr_t owner = *reinterpret_cast<const uintptr_t*>(job + 0x58), to = *reinterpret_cast<const uintptr_t*>(job + 0x28);
    if (owner < 0x10000 || to < 0x10000 || (to & 3) || !*reinterpret_cast<const uint8_t*>(job + 0x40)) return;
    OwnLock lk;
    for (const Owner& o : g_own)
        if (o.owner == owner && !o.shared && putArms(to, *reinterpret_cast<const uint32_t*>(job + 0x50), o)) {
            g_copies.fetch_add(1, std::memory_order_relaxed);
            return;
        }
}
// A fault: the copies are left alone for the rest of the session (a lock held at the fault is given back).
std::atomic<bool> g_copyFault{false};
void copyFaulted() {
    g_copyFault.store(true);
    g_ownLock.clear(std::memory_order_release);
}
void poseJobCb(uintptr_t job) {
    if (g_copyFault.load(std::memory_order_relaxed)) return;
    __try {
        poseJob(job);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        copyFaulted();
    }
}
void copyJobCb(uintptr_t job) {
    if (g_copyFault.load(std::memory_order_relaxed)) return;
    __try {
        copyJob(job);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        copyFaulted();
    }
}

// What a stage gets of a number of the body at Max: from nothing at the game's Max on.
float stageNum(int who, int stage, float ShapeFile::*what) { return g_body[who].s.*what * partOf(stage) * fatShare(who, shownMuscle(who)) + g_muscle[who].s.*what * shownAdded(who); }
float stageShoulder(int who, int stage) { return stageNum(who, stage, &ShapeFile::shoulder); }  // centimetres
float stageArmsOut(int who, int stage) { return stageNum(who, stage, &ShapeFile::armsOut); }    // degrees
// How far the arms are on their way out: as the stage that asks for them, the further one of fat and muscles. The push off the hips is whole
// a third of the way on already, as it is there to keep the hands out of the body.
Shares stageShares(int who, int stage) {
    const ShapeFile &f = g_body[who].s, &m = g_muscle[who].s;
    const float tf = partOf(stage), tm = shownAdded(who);
    const float turn = std::max(f.armsOut > 0 ? tf * fatShare(who, shownMuscle(who)) : 0.f, m.armsOut > 0 ? tm : 0.f), hip = std::max(f.hipsGap[g_st[who].muscle > 0] > kNoGap ? tf : 0.f, m.hipsGap[1] > kNoGap ? tm : 0.f);
    return {turn > 0 ? turn : 1.f, std::min(1.f, 3.f * hip)};
}
// The gap kept between arms and hips (centimetres), kNoGap: none asked for. The same at every stage above the game's.
float stageHips(int who, int stage) {  // (the fat's and the muscles': the wider one)
    const float fat = overMax(stage) && g_body[who].s.ok ? g_body[who].s.hipsGap[g_st[who].muscle > 0] : kNoGap;
    return shownAdded(who) > 0 && g_muscle[who].s.ok ? std::max(fat, g_muscle[who].s.hipsGap[1]) : fat;
}
// How a stage's belly swings: not at all up to the game's Max, then towards the body at Max.
BellyMove stageBelly(int who, int stage) {
    const float m = shownAdded(who);
    BellyMove b;
    if (overMax(stage) && g_body[who].s.ok) b = g_body[who].s.belly, b.swing *= partOf(stage) * fatShare(who, shownMuscle(who));
    else if (m > 0) b = g_muscle[who].s.belly, b.swing = 0;
    b.swing = std::min(kBellyMax, b.swing + g_muscle[who].s.belly.swing * m);
    return b;
}
// The face a stage gets: none up to the game's Max, then towards the body at Max.
Face stageFace(int who, int stage) {
    Face f{};
    for (int i = 0; i < NF; ++i) f[i] = std::min(kFaceMost, std::max(-kFaceMost, g_body[who].s.face[i] * partOf(stage) * fatShare(who, shownMuscle(who)) + g_muscle[who].s.face[i] * shownAdded(who) + g_lean[who].s.face[i] * lowPart(stage) * fatShare(who, shownMuscle(who))));
    return f;
}
// A garment's bone: GM_ and a layer (L00.., U00.., BRA, or SRFL: things worn on top of clothes), not GM_CULL.
bool garmentName(const char* s) {
    if (_strnicmp(s, "gm_", 3) != 0) return false;
    s += 3;
    if (_strnicmp(s, "bra_", 4) == 0 || _strnicmp(s, "srfl_", 5) == 0) return true;
    return (s[0] == 'L' || s[0] == 'l' || s[0] == 'U' || s[0] == 'u') && s[1] == '0' && s[2] >= '0' && s[2] <= '9' && s[3] == '_';
}

// ---- which garment a part is from, and how much larger each garment is ------------------------------------------
// Garments bring standard sets of bones (parts): GM_U01 torso, elbows, forearms (tops, dresses), GM_L01 (bottoms, dresses),
// GM_Bra. Two garments with the same set share one part on the skeleton, the last one's (game+47AF200), so one size goes
// for a layer: the largest of what the garments in it want. A part lies in its model's file right behind the model
// ({.., +0x18 its first part, .., +0xA8 name}; parts 0x80 apart), and the name tells the garment:
// "dressmini_fr1_013_slim_high_full.#dr". Colours of a garment share the model. The other garments of a layer are known by
// their items (the ped's MetaPed list, as Kerosene's metaped.cpp reads it), once each was seen as the part's owner.
enum Layer { TOP = 0, BOTTOM = 1, BRA = 2, LAYERS = 3 };
struct Fit { float size = -1, belly = -1, under = -1, chest = -1, butt = -1, hips = -1, love = -1, arms = -1; };
// under, chest, butt: the belly's, the breasts' and the butt's skin below it, this much smaller; hips: its own hips and butt, smaller;
// arms: the arms' skin below its sleeves, smaller; love: the shape's love handles, smaller on both (body.love_handles);
                                                      // percent; below 0: not set, the kind's default
std::map<std::string, Fit> g_fits;                    // by garment ("dressmini_fr1_013")
std::map<uint32_t, std::string> g_items;              // item -> its model's name
bool g_fitsDirty = false;
int g_version = 0;                                    // counts changes of any size
constexpr float kUnderDefault = 5.f, kUnderMost = 50.f;
constexpr float kDressButt = 10.f, kDressHips = 15.f;
enum Zone { BELLY = 0, CHEST = 1, BUTT = 2, ARMS = 3, ZONES = 4 };
// The skin of the belly's front and of the breasts hangs on these bones of the body (ambient_femalebody / malebody), each
// with its share of Belly Under / Chest Under: what the shape does to them is taken back by that much. Dresses have no
// weight on the belly's and little on the breasts' (the neckline's edge), so the skin below goes in, not the dress. Of the
// breasts only the bones the shape moves outward: the others would come out.
struct SkinBone { const char* name; float share; Zone zone; };
const SkinBone kSkin[] = {{"BM_Stomach", 1.f, BELLY}, {"BM_Stomach_low", 1.f, BELLY}, {"BM_Stomach_L_low", 1.f, BELLY}, {"BM_Stomach_R_low", 1.f, BELLY},
                          {"BM_StomachUpper", 0.8f, BELLY}, {"BM_pelvisFront", 0.8f, BELLY}, {"BM_L_Spine1", 0.5f, BELLY}, {"BM_R_Spine1", 0.5f, BELLY},
                          {"BM_L_Spine0", 0.5f, BELLY}, {"BM_R_Spine0", 0.5f, BELLY},
                          {"BM_L_Breast", 1.f, CHEST}, {"BM_R_Breast", 1.f, CHEST}, {"SEC_L_Mid_Breast", 1.f, CHEST}, {"SEC_R_Mid_Breast", 1.f, CHEST},
                          {"BM_L_Butt", 1.f, BUTT}, {"BM_R_Butt", 1.f, BUTT}, {"BM_pelvisRear", 1.f, BUTT}, {"BM_L_Pelvis", 0.5f, BUTT},
                          {"BM_R_Pelvis", 0.5f, BUTT}, {"BM_L_Thigh", 0.5f, BUTT}, {"BM_R_Thigh", 0.5f, BUTT},
                          {"BM_L_UpperArm", 1.f, ARMS}, {"BM_L_UpperArmLo", 1.f, ARMS}, {"BM_L_Bicep", 1.f, ARMS}, {"BM_L_Tricep", 1.f, ARMS},
                          {"BM_L_DeltoidMid", 1.f, ARMS}, {"BM_L_DeltoidFront", 1.f, ARMS}, {"BM_L_DeltoidBack", 1.f, ARMS}, {"BM_L_DeltoidDefinition", 1.f, ARMS},
                          {"BM_R_UpperArm", 1.f, ARMS}, {"BM_R_UpperArmLo", 1.f, ARMS}, {"BM_R_Bicep", 1.f, ARMS}, {"BM_R_Tricep", 1.f, ARMS},
                          {"BM_R_DeltoidMid", 1.f, ARMS}, {"BM_R_DeltoidFront", 1.f, ARMS}, {"BM_R_DeltoidBack", 1.f, ARMS}, {"BM_R_DeltoidDefinition", 1.f, ARMS}};

// "dressmini_fr1_013_slim_high_full.#dr" -> "dressmini_fr1_013": up to the number after the sex ("_fr1_", "_mr1_").
std::string garmentOf(const std::string& name) {
    for (size_t i = 0; i + 5 < name.size(); ++i)
        if (name[i] == '_' && (name[i + 1] == 'f' || name[i + 1] == 'm') && isalpha(uint8_t(name[i + 2])) && isdigit(uint8_t(name[i + 3])) && name[i + 4] == '_') {
            size_t e = i + 5;
            while (e < name.size() && isalnum(uint8_t(name[e]))) ++e;
            return name.substr(0, e);
        }
    return name.substr(0, name.find('.'));
}
// "player_story000_00_tshirtcrop_fr1_000.." -> "tshirtcrop"
std::string kindOf(const std::string& name) {
    const std::string g = garmentOf(name);
    size_t e = g.size();
    for (int k = 0; k < 2; ++k) e = e ? g.rfind('_', e - 1) : std::string::npos, e = e == std::string::npos ? 0 : e;
    if (!e) return g;
    const size_t b = g.rfind('_', e - 1);
    return g.substr(b == std::string::npos ? 0 : b + 1, e - (b == std::string::npos ? 0 : b + 1));
}
bool starts(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }
// What a garment without sizes of its own gets: below dresses the belly and the breasts go in a little;
// bottoms fit as they are.
Fit defaultFit(const std::string& name) {
    const std::string k = kindOf(name);
    if (starts(k, "dress") || starts(k, "shirtdress")) return {0.f, 0.f, kUnderDefault, kUnderDefault, kDressButt, kDressHips, 0.f, 0.f};
    for (const char* p : {"pants", "shorts", "skirt"})
        if (starts(k, p)) return {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
    return {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
}
Fit fitOf(const std::string& name) {
    Fit f = defaultFit(name);
    auto it = g_fits.find(garmentOf(name));
    if (it != g_fits.end()) {
        if (it->second.size >= 0) f.size = it->second.size;
        if (it->second.belly >= 0) f.belly = it->second.belly;
        if (it->second.under >= 0) f.under = it->second.under;
        if (it->second.chest >= 0) f.chest = it->second.chest;
        if (it->second.butt >= 0) f.butt = it->second.butt;
        if (it->second.hips >= 0) f.hips = it->second.hips;
        if (it->second.love >= 0) f.love = it->second.love;
        if (it->second.arms >= 0) f.arms = it->second.arms;
    }
    return f;
}
void saveFits() {
    std::ofstream f(g_dir + "garments.ini", std::ios::trunc);
    if (!f) return;
    f << "# Heavy Weight: clothes per garment, percent. size, belly: larger than the body. under, chest, butt, arms: the skin\n"
         "# smaller below it. hips: the garment smaller there. love: less of the shape's love handles while worn. Delete a line for the default. While the game runs: Tools > Reload Settings Files after a change.\n";
    char b[64];
    for (auto& g : g_fits) {
        if (g.second.size >= 0) snprintf(b, sizeof b, "%g", double(g.second.size)), f << "size." << g.first << "=" << b << "\n";
        if (g.second.belly >= 0) snprintf(b, sizeof b, "%g", double(g.second.belly)), f << "belly." << g.first << "=" << b << "\n";
        if (g.second.under >= 0) snprintf(b, sizeof b, "%g", double(g.second.under)), f << "under." << g.first << "=" << b << "\n";
        if (g.second.chest >= 0) snprintf(b, sizeof b, "%g", double(g.second.chest)), f << "chest." << g.first << "=" << b << "\n";
        if (g.second.butt >= 0) snprintf(b, sizeof b, "%g", double(g.second.butt)), f << "butt." << g.first << "=" << b << "\n";
        if (g.second.hips >= 0) snprintf(b, sizeof b, "%g", double(g.second.hips)), f << "hips." << g.first << "=" << b << "\n";
        if (g.second.love >= 0) snprintf(b, sizeof b, "%g", double(g.second.love)), f << "love." << g.first << "=" << b << "\n";
        if (g.second.arms >= 0) snprintf(b, sizeof b, "%g", double(g.second.arms)), f << "arms." << g.first << "=" << b << "\n";
    }
    f << "# Items seen and their models.\n";
    for (auto& i : g_items) snprintf(b, sizeof b, "item.%08X=", i.first), f << b << i.second << "\n";
    g_fitsDirty = false;
}
void loadFits() {
    for (auto& e : readIni(g_dir + "garments.ini")) {
        const float v = strtof(e.second.c_str(), nullptr);
        const float ok = std::isfinite(v) ? std::min(15.f, std::max(0.f, v)) : 0.f;
        if (starts(e.first, "size.")) g_fits[e.first.substr(5)].size = std::min(10.f, ok);
        else if (starts(e.first, "belly.")) g_fits[e.first.substr(6)].belly = ok;
        else if (starts(e.first, "under.")) g_fits[e.first.substr(6)].under = std::isfinite(v) ? std::min(kUnderMost, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "chest.")) g_fits[e.first.substr(6)].chest = std::isfinite(v) ? std::min(kUnderMost, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "butt.")) g_fits[e.first.substr(5)].butt = std::isfinite(v) ? std::min(kUnderMost, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "hips.")) g_fits[e.first.substr(5)].hips = std::isfinite(v) ? std::min(kUnderMost, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "love.")) g_fits[e.first.substr(5)].love = std::isfinite(v) ? std::min(100.f, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "arms.")) g_fits[e.first.substr(5)].arms = std::isfinite(v) ? std::min(kUnderMost, std::max(0.f, v)) : 0.f;
        else if (starts(e.first, "item.")) g_items[uint32_t(strtoul(e.first.c_str() + 5, nullptr, 16))] = e.second;
    }
}

// The name of the model a part belongs to ("" when it can't be told).
std::string modelName(uintptr_t part) {
    constexpr size_t kBack = 0x1400;
    static uint8_t b[kBack + 0x100];
    memset(b, 0, sizeof b);
    for (size_t o = 0; o < sizeof b; o += 0x80) peek(part - kBack + o, b + o, 0x80);
    for (size_t x = kBack - 0x20; x >= 8; x -= 8) {
        uintptr_t first = 0, name = 0;
        memcpy(&first, b + x + 0x18, 8);
        if (first > part || first + 0x800 < part || (part - first) % 0x80 || first < part - kBack + x) continue;
        memcpy(&name, b + x + 0xA8, 8);
        char s[96] = {};
        if (name < 0x10000) continue;
        for (size_t i = 0; i + 1 < sizeof s; ++i)
            if (!peek(name + i, s + i, 1) || !s[i]) { s[i] = 0; break; }
        const char* dot = strstr(s, ".#");
        bool plain = dot != nullptr;
        for (const char* c = s; *c && plain; ++c) plain = *c > 32 && *c < 127;
        if (plain) return std::string(static_cast<const char*>(s), dot);
    }
    return "";
}
// The ped's MetaPed components (game+FE83B0 gives the object from the ECS id by these tables; +0x160 count, +0x168 blocks
// of three 0x28-byte entries; a definition: +0x50 item, +0x54 category).
std::vector<WornItem> wornBy(uintptr_t ped) {
    std::vector<WornItem> out;
    uint32_t ecs = 0, stride = 0, n = 0;
    uintptr_t table = 0, pool = 0, arr = 0, size = 0;
    uint16_t ix = 0xFFFF;
    if (!rd(ped + kEcsOff, ecs) || (ecs & 0x3E0000) != 0x60000 || !rd(g_base + 0x0ABBEECC, stride) || !rd(g_base + 0x0ABBEED8, table) ||
        !rd(g_base + 0x0ABBEEE8, pool) || !rd(table + 2 * uint64_t((ecs & 0x1FFFF) * stride + 7), ix) || ix == 0xFFFF || !rd(pool + 0x70, arr) ||
        !rd(pool + 0x78, size))
        return out;
    const uintptr_t meta = arr + ix * size;
    if (!rd(meta + 0x160, n) || n > 256) return out;
    for (uint32_t i = 0; i < n; ++i) {
        uintptr_t block = 0, def = 0;
        WornItem w{};
        if (!rd(meta + 0x168 + i / 3 * 8, block) || !rd(block + i % 3 * 0x28, def) || !rd(def + 0x50, w)) break;
        out.push_back(w);
    }
    return out;
}
struct Cat { const char* name; const char* kind; uint8_t layers; };
constexpr uint8_t bitOf(Layer l) { return uint8_t(1u << l); }
// Clothing categories (also with "alt" and "proxy" before them): how their models' names start, the layers they fill.
const Cat kCats[] = {
    {"shirts", "shirt", bitOf(TOP)},   {"tshirts", "tshirt", bitOf(TOP)},         {"tanktops", "tanktop", bitOf(TOP)},
    {"sweatshirts", "sweatshirt", bitOf(TOP)}, {"hoodies", "hoodie", bitOf(TOP)}, {"jackets", "jacket", bitOf(TOP)},
    {"coats", "coat", bitOf(TOP)},     {"vests", "vest", bitOf(TOP)},             {"gilets", "gilet", bitOf(TOP)},
    {"basetops", "basetop", bitOf(TOP)}, {"dress", "dress", bitOf(TOP) | bitOf(BOTTOM)}, {"dress", "shirtdress", bitOf(TOP) | bitOf(BOTTOM)},
    {"costume", "costume", bitOf(TOP) | bitOf(BOTTOM)}, {"pants", "pants", bitOf(BOTTOM)}, {"shorts", "shorts", bitOf(BOTTOM)},
    {"skirts", "skirt", bitOf(TOP) | bitOf(BOTTOM)}, {"basebottoms", "basebottom", bitOf(BOTTOM)}, {"bras", "bra", bitOf(BRA)},
    {"lingerie", "lingerie", bitOf(BRA)}, {"swimsuit", "swimsuit", bitOf(TOP) | bitOf(BOTTOM) | bitOf(BRA)},
};
bool isCat(uint32_t h, const Cat& c) {
    const std::string n = c.name;
    return h == joaat(n.c_str()) || h == joaat(("alt" + n).c_str()) || h == joaat(("proxy" + n).c_str());
}

// How much of Belly a garment bone gets: the front of the waist all of it, fading out around it.
float bellyShare(const char* s) {
    const char* p = strstr(s, "_C_");
    if (!p) return 0;
    p += 3;
    const char* side = strrchr(p, '_');
    if (!side) return 0;
    const bool front = !strcmp(side, "_CF") || !strcmp(side, "_LF") || !strcmp(side, "_RF"), flank = !strcmp(side, "_L") || !strcmp(side, "_R");
    if (!strncmp(p, "Spine0", 6) || !strncmp(p, "Spine1", 6)) return front ? 1.f : flank ? 0.4f : 0.f;
    if (!strncmp(p, "Pelvis", 6)) return front ? 0.7f : 0.f;
    if (!strncmp(p, "Spine3", 6)) return front ? 0.4f : 0.f;
    return 0;
}
// How much of Hips a bone of the bottoms' set takes back. The shape moves these bones twice as far out as the tops' set
// (270 mm against 140 at the back of the hips, Lucia's Max), which puts most dresses 60-80 mm behind her. The
// shares were fitted on the dresses' meshes: all of it at the cheeks, little at the lower back and below, where they are close.
float hipShare(const char* s) {
    static const struct { const char* name; float share; } k[] = {
        {"GM_L01_C_Pelvis_LB", 1.f}, {"GM_L01_C_Pelvis_RB", 1.f}, {"GM_L01_C_Pelvis_L", 0.8f}, {"GM_L01_C_Pelvis_R", 0.8f}, {"GM_L01_C_Pelvis_CB", 0.5f},
        {"GM_L01_L_ThighButt_CB", 0.7f}, {"GM_L01_R_ThighButt_CB", 0.7f}, {"GM_L01_L_Thigh01_O", 0.5f}, {"GM_L01_R_Thigh01_O", 0.5f}};
    for (auto& b : k)
        if (_stricmp(s, b.name) == 0) return b.share;
    return 0;
}
// What a skeleton's clothes are and the size each layer gets.
struct Dressed {
    std::string owner[LAYERS];   // the model whose part the layer has
    std::string others[LAYERS];  // garments sharing it
    Fit fit[LAYERS];
    bool has[LAYERS] = {};
    float love = 0;              // and of the shape's love handles
    float in[ZONES] = {};        // the belly's, breasts' and butt's skin: the most any of them asks for
};
int layerOf(const char* bone) {
    if (_strnicmp(bone, "gm_bra", 6) == 0) return BRA;
    return bone[3] == 'L' || bone[3] == 'l' ? BOTTOM : TOP;  // GM_SRFL (things on top of clothes) goes with the top
}
template <class F> void eachPart(const Skel& s, F f) {  // f(part, its bones, their number, index of the first)
    uint32_t bone = 0;
    for (uint32_t i = 0; i < s.parts && bone < s.count; ++i) {
        uintptr_t part = 0, list = 0;
        uint16_t n = 0;
        if (!rd(s.obj + 0x18 + i * 8, part) || !rd(part + 0x6C, n)) return;
        if (n && rd(part + 0x28, list)) f(part, list, n, bone);
        bone += n;
    }
}
bool boneName(uintptr_t rec, char* out, size_t n) {
    uintptr_t name = 0;
    memset(out, 0, n);
    if (!rd(rec + 0x30, name)) return false;
    for (size_t i = 0; i + 1 < n; ++i)
        if (!peek(name + i, out + i, 1)) return false;
        else if (!out[i]) return true;
    return true;
}
Dressed dressedAs(const Skel& s, const std::vector<WornItem>& worn) {
    Dressed d;
    bool main[LAYERS] = {};
    eachPart(s, [&](uintptr_t part, uintptr_t list, uint16_t n, uint32_t) {
        char a[32], z[32];
        if (!boneName(list, a, sizeof a) || !garmentName(a) || _strnicmp(a, "gm_srfl", 7) == 0) return;
        const int l = layerOf(a);
        boneName(list + size_t(n - 1) * 0x50, z, sizeof z);
        const bool torso = l == BRA || strstr(z, "_C_Spine") != nullptr;  // the layer's main part names the garment
        d.has[l] = true;
        if (d.owner[l].empty() || (torso && !main[l])) {
            const std::string m = modelName(part);
            if (!m.empty()) d.owner[l] = m, main[l] = torso;
        }
    });
    for (int l = 0; l < LAYERS; ++l) {
        if (!d.has[l]) continue;
        d.fit[l] = d.owner[l].empty() ? Fit{0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f} : fitOf(d.owner[l]);
        // the owner's item: the one whose category its name starts with
        const std::string kind = d.owner[l].empty() ? "" : kindOf(d.owner[l]);
        std::vector<uint32_t> match, rest;
        for (const WornItem& w : worn)
            for (const Cat& c : kCats) {
                if (!(c.layers & bitOf(Layer(l))) || !isCat(w.cat, c)) continue;
                if (!kind.empty() && starts(kind, c.kind)) { match.push_back(w.item); rest.erase(std::remove(rest.begin(), rest.end(), w.item), rest.end()); break; }
                if (std::find(rest.begin(), rest.end(), w.item) == rest.end()) rest.push_back(w.item);
            }
        if (match.size() == 1) {
            auto& known = g_items[match[0]];
            if (known != d.owner[l]) known = d.owner[l], g_fitsDirty = true;
        } else {
            rest.insert(rest.end(), match.begin(), match.end());
        }
        for (uint32_t item : rest) {
            auto it = g_items.find(item);
            if (it == g_items.end() || garmentOf(it->second) == garmentOf(d.owner[l])) continue;
            const Fit f = fitOf(it->second);
            d.fit[l].size = std::max(d.fit[l].size, f.size), d.fit[l].belly = std::max(d.fit[l].belly, f.belly);
            d.fit[l].under = std::max(d.fit[l].under, f.under), d.fit[l].chest = std::max(d.fit[l].chest, f.chest);
            d.fit[l].butt = std::max(d.fit[l].butt, f.butt), d.fit[l].hips = std::max(d.fit[l].hips, f.hips);
            d.fit[l].love = std::max(d.fit[l].love, f.love), d.fit[l].arms = std::max(d.fit[l].arms, f.arms);
            d.others[l] += (d.others[l].empty() ? "" : ", ") + garmentOf(it->second);
        }
        d.in[BELLY] = std::max(d.in[BELLY], d.fit[l].under), d.in[CHEST] = std::max(d.in[CHEST], d.fit[l].chest), d.in[BUTT] = std::max(d.in[BUTT], d.fit[l].butt);
        d.love = std::max(d.love, d.fit[l].love), d.in[ARMS] = std::max(d.in[ARMS], l == TOP ? d.fit[l].arms : 0.f);
    }
    return d;
}
// The belly's, breasts' and butt's skin bones, added to k to go in by d.in.
void addSkin(const Skel& s, const Dressed& d, SkelSet& k) {
    for (const SkinBone& b : kSkin) {
        const float in = d.in[b.zone] * b.share * 0.01f;
        if (in <= 0) continue;
        const int bone = boneIndex(s.obj, b.name);
        if (bone < 0 || k.n >= kEnts) continue;
        eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) {
            float r[12];
            if (bone < int(first) || bone >= int(first + n) || !peek(list + size_t(bone - first) * 0x50, r, sizeof r)) return;
            if (!std::isfinite(r[4] + r[5] + r[6] + r[8] + r[9] + r[10])) return;
            Ent& e = k.e[k.n++];
            e = Ent{};
            e.bone = bone, e.grow = -in, e.skin = true;
            if (b.zone == ARMS) e.most = 0.35f;  // the arms are fat by their bones' scale more than their place
            memcpy(e.t0, r + 4, 12), memcpy(e.s0, r + 8, 12);
        });
    }
}
// The skeleton's garment bones with their rest places and shares, added to k.
void addGarments(const Skel& s, const Dressed& d, SkelSet& k) {
    static const std::set<uint32_t> known = [] {
        std::set<uint32_t> h;
        for (const char* n : kKnownBones) h.insert(joaat(n));
        return h;
    }();
    eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) {
        for (uint32_t j = 0; j < n && first + j < s.count && k.n < kEnts; ++j) {
            float r[20];
            if (!peek(list + size_t(j) * 0x50, r, sizeof r)) break;
            uint32_t hash = 0;
            char text[32];
            memcpy(&hash, r + 7, 4);
            const bool named = boneName(list + size_t(j) * 0x50, text, sizeof text) && garmentName(text);
            if (!named && !known.count(hash)) {
                if (j == 0) break;  // not a garment's part
                continue;
            }
            const Fit& f = d.fit[named ? layerOf(text) : TOP];
            const float grow = (std::max(0.f, f.size) + (named ? std::max(0.f, f.belly) * bellyShare(text) -
                                                                      std::max(0.f, f.hips) * hipShare(text) : 0.f)) * 0.01f;
            if (grow == 0) continue;
            if (!std::isfinite(r[4] + r[5] + r[6] + r[8] + r[9] + r[10])) continue;
            Ent& e = k.e[k.n++];
            e = Ent{};
            e.grow = grow, e.bone = int(first + j);
            memcpy(e.t0, r + 4, 12), memcpy(e.s0, r + 8, 12);
        }
    });
}

// The shoulders' bones that don't hang on the upper arm but on the clavicle or the spine: the body's own (skin, and the
// many sleeveless, cap-sleeve and tight tops hung on it) and the clothes'. Left where they are, the arms go out and the
// shoulders don't. Each follows by its share, fitted on the meshes of both characters so that the offset fades in from the
// neck to the arm.
struct Follow { const char* name; float share; };
const Follow kBodyFollow[] = {{"BM_L_DeltoidMid", 1.f}, {"BM_L_DeltoidFront", 1.f}, {"BM_L_DeltoidBack", 1.f}, {"BM_L_Scapula", 1.f}, {"BM_L_Trapezius", 0.35f},
                              {"BM_L_Pectoralis", 0.5f}, {"BM_L_PectoralisLo", 0.5f}, {"BM_R_DeltoidMid", 1.f}, {"BM_R_DeltoidFront", 1.f},
                              {"BM_R_DeltoidBack", 1.f}, {"BM_R_Scapula", 1.f}, {"BM_R_Trapezius", 0.35f}, {"BM_R_Pectoralis", 0.5f}, {"BM_R_PectoralisLo", 0.5f}};
// "GM_U01_L_Delt_O" -> its share and side ('L', 'R'); 0: it doesn't.
float garmentFollow(const char* s, char* side) {
    const char* p = strlen(s) > 9 ? strchr(s + 3, '_') : nullptr;  // after the layer
    if (!p || (p[1] != 'L' && p[1] != 'R') || p[2] != '_') return 0;
    *side = p[1];
    static const Follow k[] = {{"Delt_O", 0.9f}, {"Delt_F", 0.9f}, {"Delt_B", 1.f}, {"Armpit", 1.f}, {"Trap", 0.3f}};
    for (const Follow& f : k)
        if (_stricmp(p + 3, f.name) == 0) return f.share;
    return 0;
}
int parentOf(const Skel& s, int bone) {  // Kerosene's reading
    uint32_t n0 = 0;
    uintptr_t a = 0, list = 0;
    int16_t p = -1;
    if (bone < 0 || !rd(s.obj + 0x1D0, n0)) return -1;
    if (bone < int(n0)) return rd(s.obj + 0x18, a) && rd(a + 0x40, list) && rd(list + size_t(bone) * 2, p) ? p : -1;
    return rd(s.obj + 0x198, list) && rd(list + size_t(bone - n0) * 2, p) ? p : -1;
}
void addShoulders(const Skel& s, SkelSet& k) {
    const int clav[2] = {boneIndex(s.obj, "skel_l_clavicle"), boneIndex(s.obj, "skel_r_clavicle")};
    auto follow = [&](int bone, uintptr_t rec, float share, char side) {
        float r[12];
        const int parent = parentOf(s, bone), c = clav[side == 'R'];
        if (bone < 0 || parent < 0 || c < 0 || !peek(rec, r, sizeof r) || !std::isfinite(r[4] + r[5] + r[6] + r[8] + r[9] + r[10])) return;
        int at = 0;
        while (at < k.n && (k.e[at].bone != bone || k.e[at].arm)) ++at;  // one entry a bone: it may have a size already
        if (at == k.n) {
            if (k.n >= kEnts) return;
            Ent& e = k.e[k.n++];
            e = Ent{};
            e.bone = bone, e.skin = true;
            memcpy(e.t0, r + 4, 12), memcpy(e.s0, r + 8, 12);
        }
        k.e[at].follow = share, k.e[at].parent = parent, k.e[at].clav = c;
    };
    int body[sizeof kBodyFollow / sizeof kBodyFollow[0]];
    for (size_t i = 0; i < sizeof body / sizeof body[0]; ++i) body[i] = boneIndex(s.obj, kBodyFollow[i].name);
    eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) {
        for (size_t i = 0; i < sizeof body / sizeof body[0]; ++i)
            if (body[i] >= int(first) && body[i] < int(first + n)) follow(body[i], list + size_t(body[i] - first) * 0x50, kBodyFollow[i].share, kBodyFollow[i].name[3]);
        char text[32];
        if (!boneName(list, text, sizeof text) || !garmentName(text)) return;
        for (uint32_t j = 0; j < n; ++j) {
            char side = 0;
            const float share = boneName(list + size_t(j) * 0x50, text, sizeof text) && garmentName(text) ? garmentFollow(text, &side) : 0.f;
            if (share > 0) follow(int(first + j), list + size_t(j) * 0x50, share, side);
        }
    });
}

// ---- the belly's bones -----------------------------------------------------------------------------------------------
// The skin's (BM_Stomach_L/R_low hang on BM_Stomach_low and go along) and the clothes' front. The clothes' shares follow how far the
// game moves the same bones when he breathes (Spine1 and 0 all of it in front, about 0.7 beside, little at the sides); lower
// down more than that, since a belly hangs there, and the skin below a top or a waistband mustn't come through.
bool g_bellyOn = true;   // the menu's
bool g_hipsOn = true;    // the menu's: arms off the hips
Swing g_swings[kSkels];  // kept by skeleton while bound; only the tick gives them out
struct WobBone { const char* name; float share, mix; };
const WobBone kWobSkin[] = {{"BM_Stomach", 0.9f, 0.2f}, {"BM_Stomach_low", 1.f, 1.f}, {"BM_StomachUpper", 0.4f, 0.f}, {"BM_pelvisFront", 0.35f, 1.f},
                            {"BM_L_Spine1", 0.3f, 0.2f}, {"BM_R_Spine1", 0.3f, 0.2f}, {"BM_L_Spine0", 0.4f, 0.7f}, {"BM_R_Spine0", 0.4f, 0.7f}};
bool wobShare(const char* s, float& share, float& mix) {  // a garment's bone, GM_<layer>_C_<where>_<side>
    if (!garmentName(s)) return false;
    const char* p = strstr(s, "_C_");
    const char* side = p ? strrchr(p + 3, '_') : nullptr;
    if (!side) return false;
    p += 3;
    static const struct { const char* where; float front, beside, flank, mix; } k[] = {
        {"Spine3", 0.35f, 0.3f, 0.f, 0.f}, {"Spine1", 0.9f, 0.7f, 0.15f, 0.2f}, {"Spine0", 1.f, 0.8f, 0.25f, 0.7f}, {"Pelvis", 0.7f, 0.5f, 0.1f, 1.f}, {"Thigh01", 0.25f, 0.f, 0.f, 1.f}};
    for (auto& b : k)
        if (size_t(side - p) == strlen(b.where) && !_strnicmp(p, b.where, strlen(b.where))) {
            share = !_stricmp(side, "_CF") ? b.front : !_stricmp(side, "_LF") || !_stricmp(side, "_RF") ? b.beside : !_stricmp(side, "_L") || !_stricmp(side, "_R") ? b.flank : 0.f;
            mix = b.mix;
            return share > 0;
        }
    return false;
}
Swing* swingOf(uintptr_t skel, const std::vector<uintptr_t>& bound) {
    Swing* free = nullptr;
    for (Swing& w : g_swings) {
        if (w.skel == skel) return &w;
        if (!free && std::find(bound.begin(), bound.end(), w.skel) == bound.end()) free = &w;
    }
    if (free) *free = Swing{}, free->skel = skel;
    return free;
}
// A bone's place at rest in the whole skeleton's space: rotation (x, y, z, w), then place.
bool restOf(const Skel& s, int bone, float* out, int deep = 0) {
    uintptr_t rec = 0;
    eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) { if (bone >= int(first) && bone < int(first) + n) rec = list + size_t(bone - int(first)) * 0x50; });
    float l[12];
    if (bone < 0 || deep > 24 || !rec || !peek(rec, l, sizeof l)) return false;
    for (int i = 0; i < 7; ++i) if (!std::isfinite(l[i])) return false;
    const int up = parentOf(s, bone);
    if (up < 0 || up == bone) { memcpy(out, l, 28); return true; }
    float p[7];
    if (!restOf(s, up, p, deep + 1)) return false;
    out[0] = p[3] * l[0] + p[0] * l[3] + p[1] * l[2] - p[2] * l[1], out[1] = p[3] * l[1] - p[0] * l[2] + p[1] * l[3] + p[2] * l[0];
    out[2] = p[3] * l[2] + p[0] * l[1] - p[1] * l[0] + p[2] * l[3], out[3] = p[3] * l[3] - p[0] * l[0] - p[1] * l[1] - p[2] * l[2];
    rotate(p, l + 4, out + 4);
    for (int a = 0; a < 3; ++a) out[4 + a] += p[4 + a];
    return true;
}
// The surface the arms are kept off: the skin, by the body's own bones, so it takes every shape along and no clothes matter.
void addHips(const Skel& s, SkelSet& k, float gap, int who) {
    k.gap = gap == kNoGap ? kNoGap : gap * 0.01f;
    if (gap == kNoGap) return;
    static const char* const kArm[2][4] = {{"skel_l_upperarm", "skel_l_forearm", "skel_l_hand", "skel_l_clavicle"}, {"skel_r_upperarm", "skel_r_forearm", "skel_r_hand", "skel_r_clavicle"}};
    k.ring = kRing[who];
    bool used[kRingBones] = {};
    for (int r = 0; r < kRings; ++r) for (int i = 0; i < kRingPoints; ++i) for (const auto& b : k.ring[r][i].by) if (b.share) used[b.bone] = true;
    for (int i = 0; i < 2; ++i) {
        SkelSet::Side& h = k.hips[i];
        h = {};
        for (int a = 0; a < 4; ++a) h.arm[a] = boneIndex(s.obj, kArm[i][a]);
        float rest[kRingBones][7];
        h.ok = true;
        for (int b = 0; b < kRingBones; ++b) {
            h.by[b] = -1;
            if (!used[b]) continue;
            std::string name = kRingBone[b];
            if (const size_t at = name.find("_l_"); i && at != std::string::npos) name[at + 1] = 'r';
            h.by[b] = boneIndex(s.obj, name.c_str());
            if (h.by[b] < 0 || !restOf(s, h.by[b], rest[b])) { h.ok = false; break; }
        }
        if (!h.ok) continue;
        for (int r = 0; r < kRings; ++r)
            for (int p = 0; p < kRingPoints; ++p)
                for (int b = 0; b < kRingShares; ++b) {
                    const RingPoint& q = k.ring[r][p];
                    if (!q.by[b].share) continue;
                    const float* o = rest[q.by[b].bone];
                    const float d[3] = {(i ? -0.001f : 0.001f) * q.at[0] - o[4], 0.001f * q.at[1] - o[5], 0.001f * q.at[2] - o[6]}, back[4] = {-o[0], -o[1], -o[2], o[3]};
                    rotate(back, d, h.at[r][p][b]);
                }
    }
    if (!k.hips[0].ok || !k.hips[1].ok) { static bool said = false; if (!said) said = true, logf("arms off the hips: %s's skeleton has not all the bones for it", whoName(who)); }
}
void addBelly(const Skel& s, SkelSet& k, const BellyMove& m, Swing* swing) {
    k.nw = 0, k.belly = g_bellyOn ? m.swing * 0.01f : 0.f, k.swing = swing;
    k.hz = 4.2f - 2.4f * m.soft * 0.01f, k.zeta = 0.5f - 0.4f * m.rest * 0.01f;
    if (k.belly <= 0 || !swing) return;
    for (int i = 0; i < 2; ++i) k.anchor[i] = boneIndex(s.obj, i ? "bm_stomach_low" : "bm_stomach"), k.above[i] = parentOf(s, k.anchor[i]);
    if (k.anchor[0] < 0 || k.anchor[1] < 0 || k.above[0] < 0 || k.above[1] < 0) return;
    auto add = [&](int bone, float share, float mix) {
        const int up = parentOf(s, bone);
        if (bone < 0 || up < 0 || k.nw >= kWobs) return;
        Wob& w = k.w[k.nw++];
        w = Wob{};
        w.bone = bone, w.parent = up, w.share = share, w.mix = mix;
    };
    for (const WobBone& b : kWobSkin) add(boneIndex(s.obj, b.name), b.share, b.mix);
    eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) {
        char text[32];
        float share = 0, mix = 0;
        if (!boneName(list, text, sizeof text) || !garmentName(text)) return;
        for (uint32_t j = 0; j < n && first + j < s.count; ++j)
            if (boneName(list + size_t(j) * 0x50, text, sizeof text) && wobShare(text, share, mix)) add(int(first + j), share, mix);
    });
}

bool g_on = true;
std::map<uintptr_t, float> g_love;      // per ped: the love handles its clothes take back, percent
float loveOf(uintptr_t ped) {
    auto it = g_love.find(ped);
    return it != g_love.end() ? it->second * 0.01f : 0.f;
}
Dressed g_dressed;                      // what the menu shows: the wardrobe's double when there is one, else the played ped
std::string g_said[2];                  // per character
float g_want[3] = {-1.f, 0.f, 0.f};            // what's bound now: {g_version, shoulder width cm, arms out degrees}
struct Want { uintptr_t ped; int who, stage; };  // a ped to dress; the played one first, then its twins, then the other character
// What a set was bound to: a skeleton is the same object while clothes stream in (a load, a change of clothes), but
// its bone count grows, so the count is part of it; and every few seconds it's bound again anyway (cheap).
struct Bound {
    uintptr_t ped, skel;
    int slots;  // not compared: they change with the light skeleton, and everything is bound by bone
    uint32_t count;
    uint64_t sig;
    int who, stage;
    bool operator==(const Bound& o) const { return who == o.who && stage == o.stage && ped == o.ped && skel == o.skel && count == o.count && sig == o.sig; }
    bool operator!=(const Bound& o) const { return !(*this == o); }
};
std::vector<Bound> g_bound;
double g_checkAt = 0, g_bindAt = -1, g_refreshAt = 0, g_sayAt = -1;
int g_ents = -1;
bool g_saidFault = false;

void unbind() {
    if (g_live.load()) g_live.store(nullptr, std::memory_order_release);
    g_bound.clear();
    g_ents = -1;
    g_want[0] = -1, g_want[1] = g_want[2] = 0;
    g_said[0].clear(), g_said[1].clear();
    g_dressed = {};
    g_love.clear();
    g_moved.store(0.f), g_sunk.store(0.f);
    g_sayAt = -1;
}
// Those at a stage of the game's own (or off), and without added muscles: nothing.
bool shaped(const Want& w) { return overMax(w.stage) || shownAdded(w.who) > 0; }
void tick(std::vector<Want> peds) {
    if (g_fault.load()) {
        if (!g_saidFault) g_saidFault = true, logf("clothes: a fault while posing: clothes size and shoulder width are off until restart");
        return unbind();
    }
    float want[3] = {};
    const int played = g_pedWho;
    want[0] = float(g_version);
    for (const Want& w : peds)
        if (w.who == played && shaped(w)) want[1] = stageShoulder(w.who, w.stage), want[2] = stageArmsOut(w.who, w.stage);
    peds.erase(std::remove_if(peds.begin(), peds.end(), [](const Want& w) { return w.who < 0 || !shaped(w); }), peds.end());
    if (!g_on || peds.empty()) return unbind();
    if (!g_why.empty()) return;
    if (!g_hook || !g_hook->installed || g_hook->cb != reinterpret_cast<void*>(&poseCb)) {
        if (g_now < g_retryAt) return;
        const std::string why = install();
        if (!why.empty()) {
            if (++g_tries < 4 && why.find("stayed inside") != std::string::npos) {
                g_retryAt = g_now + 5.0;
                return;
            }
            g_why = why;
            logf("clothes size and shoulder width can't run: %s", why.c_str());
            return;
        }
    }
    bool again = memcmp(want, g_want, sizeof want) != 0;
    if (g_now >= g_checkAt || again) {  // a skeleton changes with a load, a model change, other clothes
        g_checkAt = g_now + 0.25;
        std::vector<Bound> now;
        for (const Want& p : peds) {
            Skel s;
            if (now.size() < size_t(kSkels) && openSkel(p.ped, s)) now.push_back({p.ped, s.obj, s.n, s.count, s.sig, p.who, p.stage});
        }
        if (now != g_bound) again = true;
        if (g_now >= g_refreshAt) again = true, g_refreshAt = g_now + 3.0;
        if (!again) return;
        if (g_now - g_bindAt < 0.1) return;  // a set a pose thread may still read is never the one refilled
        g_bindAt = g_now;
        Set* live = g_live.load();
        Set* S = &g_sets[g_next];
        g_next = (g_next + 1) % 3;
        S->wide = false, S->ns = 0;
        int ents = 0;
        g_love.clear();
        Dressed dress[2];  // per character: the last of its peds (the played one's double, when there is one)
        int stages[2] = {-1, -1};
        g_dressed = {};
        std::vector<uintptr_t> skels;  // those in use: bound before or now
        for (const Bound& b : now) skels.push_back(b.skel);
        if (live)
            for (int i = 0; i < live->ns; ++i) skels.push_back(live->s[i].skel);
        for (auto& pk : now) {
            Skel s;
            if (!openSkel(pk.ped, s)) continue;
            SkelSet& k = S->s[S->ns++];
            k.skel = s.obj, k.sig = s.sig, k.count = s.count, k.n = 0;
            k.shoulder = stageShoulder(pk.who, pk.stage) * 0.01f, k.part = stageShares(pk.who, pk.stage), k.turn = stageArmsOut(pk.who, pk.stage) / k.part.turn * kDeg;
            addHips(s, k, g_hipsOn ? stageHips(pk.who, pk.stage) : kNoGap, pk.who);
            S->wide = S->wide || k.shoulder != 0 || k.turn > 0 || k.gap > kNoGap;
            if (k.shoulder != 0 || k.turn > 0 || k.gap > kNoGap)
                for (const char* b : {"skel_l_upperarm", "skel_r_upperarm"}) {
                    const int bone = boneIndex(s.obj, b);
                    float r[12] = {};
                    eachPart(s, [&](uintptr_t, uintptr_t list, uint16_t n, uint32_t first) {
                        if (bone >= int(first) && bone < int(first + n)) peek(list + size_t(bone - first) * 0x50, r, sizeof r);
                    });
                    if (bone < 0 || r[4] == 0) continue;
                    Ent& e = k.e[k.n++];
                    e = Ent{};
                    e.arm = true, e.bone = bone, e.side = b[5] == 'l' ? 1.f : -1.f, e.fore = boneIndex(s.obj, b[5] == 'l' ? "skel_l_forearm" : "skel_r_forearm");
                    memcpy(e.t0, r + 4, 12);
                }
            Dressed& d = dress[pk.who];
            d = dressedAs(s, wornBy(pk.ped));
            if (!overMax(pk.stage)) {  // muscles only: the garments' sizes are for the fat stages
                for (Fit& f : d.fit) f = Fit{0, 0, 0, 0, 0, 0, 0, 0};
                for (float& v : d.in) v = 0;
                d.love = 0;
            }
            stages[pk.who] = pk.stage;
            if (pk.who == played) g_dressed = d;  // the Clothes page
            if (d.love > 0) g_love[pk.ped] = d.love;
            addGarments(s, d, k);
            addSkin(s, d, k);
            if (k.shoulder != 0) addShoulders(s, k);
            addBelly(s, k, stageBelly(pk.who, pk.stage), swingOf(s.obj, skels));
            if (live)  // what the pose threads saw so far stays (a bone that isn't set again holds our last value)
                for (int i = 0; i < live->ns; ++i) {
                    const SkelSet& o = live->s[i];
                    if (o.skel != k.skel || o.sig != k.sig || o.count != k.count) continue;
                    static int16_t at[4097];  // (a skeleton has no more bones: openSkel)
                    memset(at, 0xFF, sizeof at);
                    for (int j = 0; j < o.n; ++j) at[o.e[j].bone] = int16_t(j);
                    for (int j = 0; j < k.n; ++j)
                        if (const int f = at[k.e[j].bone]; f >= 0) k.e[j].t = o.e[f].t, k.e[j].s = o.e[f].s;
                    for (int j = 0; j < k.nw; ++j)
                        for (int f = 0; f < o.nw; ++f)
                            if (o.w[f].bone == k.w[j].bone) { k.w[j].t = o.w[f].t; break; }
                }
            ents += k.n;
        }
        g_live.store(S, std::memory_order_release);
        for (int w = 0; w < 2; ++w) {
        if (stages[w] < 0) { g_said[w].clear(); continue; }
        const Dressed& d = dress[w];
        char line[640];
        int at = snprintf(line, sizeof line, "%s stage %s: shoulder width %.2f cm, arms out %.1f deg, arm gap %s, belly physics %.0f%%", whoName(w), kStageName[stages[w]], stageShoulder(w, stages[w]), stageArmsOut(w, stages[w]), !g_hipsOn || stageHips(w, stages[w]) == kNoGap ? "off" : std::to_string(stageHips(w, stages[w])).substr(0, 4).c_str(), g_bellyOn ? stageBelly(w, stages[w]).swing : 0.f);
        static const char* const kLayer[LAYERS] = {"top", "bottoms", "bra"};
        for (int l = 0; l < LAYERS; ++l)
            if (d.has[l] && at > 0 && at < int(sizeof line))
                at += snprintf(line + at, sizeof line - at, ", %s %s%s%s +%.1f%% belly +%.1f%%", kLayer[l], d.owner[l].empty() ? "?" : d.owner[l].c_str(),
                               d.others[l].empty() ? "" : " with ", d.others[l].c_str(), d.fit[l].size, d.fit[l].belly);
        if (at > 0 && at < int(sizeof line)) snprintf(line + at, sizeof line - at, ", under: belly -%.1f%% chest -%.1f%% butt -%.1f%% arms -%.1f%%, hips -%.1f%%, love handles -%.1f%%", d.in[BELLY],
                                                        d.in[CHEST], d.in[BUTT], d.in[ARMS], std::max(0.f, d.fit[BOTTOM].hips), d.love);
        if (g_said[w] != line || now.size() != g_bound.size()) {
            g_said[w] = line;
            logf("clothes: %s (%d skeleton%s, %d bones)", line, S->ns, S->ns == 1 ? "" : "s", ents);
            g_sayAt = g_now + 1.5;
        }
        }
        memcpy(g_want, want, sizeof want);
        if (now != g_bound) {
            uintptr_t keep[kSkels];
            size_t nk = 0;
            for (const Bound& a : now)
                for (const Bound& b : g_bound)  // (other parts: its frames are laid out anew)
                    if (a.skel == b.skel && a.sig == b.sig && a.count == b.count && nk < size_t(kSkels)) { keep[nk++] = a.skel; break; }
            forgetOwners(keep, nk);
        }
        g_bound = now;
        g_ents = ents;
    }
    if (g_sayAt > 0 && g_now >= g_sayAt) {
        g_sayAt = -1;
        logf("clothes: moved off the body by up to %.1f mm, the skin under them in by up to %.1f mm; arms in the frame: %d, in copies: %d, turned: %d, belly swung by up to %.1f mm%s%s", g_moved.load() * 1000.f, g_sunk.load() * 1000.f, g_inFrame.load(),
             g_copies.load(), g_turned.load(), g_swung.exchange(0.f) * 1000.f, g_sharedOwner.load() ? " (an owner is shared)" : "", g_copyFault.load() ? " (a fault: copies left alone)" : "");
    }
}
}  // namespace cfit

// ---- the face's own shape, fatter by stage ----
// A person's face is offsets on the shared head mesh (.#fid: 1, min xyz, scale xyz, 0, then 8 bytes a vertex), in a streamed
// buffer. The layer copies such a buffer to the card once, when it is made (vodka pieces.rs), and again only after one of
// three game functions has run, for the buffer its object points to (pieces::filled). So: a dummy object, and a few bytes
// behind the layer's detour of game+9B1CC0 that return at once for it. The layer then sends our range again.
namespace face {
constexpr uint32_t kFill = 0x009B1CC0, kBehind = kFill + 8;
const uint8_t kSig[16] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x38, 0x01, 0x00, 0x00, 0x48, 0x89, 0x4C, 0x24, 0x70};  // four pushes; sub rsp,138h; mov [rsp+70h],rcx
struct Page { uint8_t code[64]; alignas(16) uint8_t owner[64], copy[64], buffer[64]; };
Page* g_page = nullptr;
bool g_in = false;
bool install() {
    if (g_in) return true;
    uint8_t first = 0;
    if (!rd(g_base + kFill, first) || first != 0xE9 || !sigOk(kBehind, kSig, sizeof kSig)) return logf("face: game+%X isn't as expected (the layer's detour, 1.0.2.1)", kFill), false;
    if (!g_page) g_page = static_cast<Page*>(VirtualAlloc(nullptr, sizeof(Page), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));  // (never freed)
    if (!g_page) return false;
    memset(g_page, 0, sizeof *g_page);
    uint8_t* c = g_page->code;
    const uint64_t owner = uint64_t(g_page->owner), back = g_base + kBehind + sizeof kSig;
    *c++ = 0x48, *c++ = 0xB8, memcpy(c, &owner, 8), c += 8;                  // mov rax, the dummy
    for (uint8_t b : {0x48, 0x39, 0xC1, 0x75, 0x09, 0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F, 0xC3}) *c++ = b;  // cmp rcx,rax; jne +9; pop r12..r15; ret
    memcpy(c, kSig, sizeof kSig), c += sizeof kSig;
    for (uint8_t b : {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}) *c++ = b;         // jmp back
    memcpy(c, &back, 8);
    uintptr_t to = uintptr_t(g_page->copy);
    memcpy(g_page->owner + 32, &to, 8);
    to = uintptr_t(g_page->buffer), memcpy(g_page->copy + 32, &to, 8);
    FlushInstructionCache(GetCurrentProcess(), g_page, sizeof *g_page);
    uint8_t patch[16] = {0xFF, 0x25, 0, 0, 0, 0};
    const uint64_t code = uint64_t(g_page->code);
    memcpy(patch + 6, &code, 8), patch[14] = patch[15] = 0x90;
    for (int i = 0; i < 20 && !g_in; ++i) g_in = patchQuiet(reinterpret_cast<uint8_t*>(g_base + kBehind), patch, 16);
    logf("face: the way to send a buffer again %s", g_in ? "is in" : "couldn't be put in");
    return g_in;
}
void sendAgain(uintptr_t memory, uint32_t len) {
    const uint32_t count = len / 8;
    const uint16_t stride = 8;
    memcpy(g_page->buffer + 8, &count, 4), memcpy(g_page->buffer + 0xC, &stride, 2), memcpy(g_page->buffer + 0x18, &memory, 8);
    reinterpret_cast<uint64_t (*)(void*, uint64_t, uint64_t, uint64_t)>(g_base + kFill)(g_page->owner, 0, 0, 0);
}
// faces.bin (research/face/pack.py, then strip.py): for Jason and Lucia, each at four levels of detail, how the game's own buffer is told (its
// length, entries, first entry and a hash of header and entries) and for each vertex our three shapes at 100 %, in micrometres:
// fat of the cheeks, the jaw and under the chin; which vertex is which in a buffer is known exactly (a mesh less the base
// head is its .#fid). The game's buffers themselves aren't in it: they are taken from the game's memory when first seen, before
// anything is written, and kept in memory that outlives the addon (an Insert reload can find ours in place).
struct Shape { std::vector<uint8_t> own; std::vector<float> at; std::vector<int16_t> fat; uint32_t len = 0, n = 0; uint64_t first = 0, hash = 0; };
Shape g_shape[2][4];
int g_loaded = 0;  // 1 there, -1 not
constexpr const char* kKeptEnv = "WEIGHTSTAGES_FACES";
constexpr uint64_t kKeptMagic = 0x3230454341465357ull;  // "WSFACE02"
constexpr size_t kKeptEach = 0x40000;
struct Kept { uint64_t magic; uint64_t there[2][4]; };  // then 8 x kKeptEach bytes
uint8_t* g_kept = nullptr;
uint64_t hashOf(const uint8_t* b, size_t n) {
    uint64_t h = 1469598103934665603ull, v;
    for (size_t i = 0; i + 8 <= n; i += 8) memcpy(&v, b + i, 8), h = (h ^ v) * 1099511628211ull;
    return h;
}
constexpr uint32_t kOurs = 0x57530000u;  // in the header's last four bytes (0 in the game's): ours, | who << 4 | level
// The x and y of an offset have 24 bits, z 16: x in bits 8-31, y's low byte in 0-7 and the rest in 32-47, z in 48-63.
void unpack(const uint8_t* b, uint32_t n, float* at) {
    float h[6];
    memcpy(h, b + 4, 24);
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t v;
        memcpy(&v, b + 0x20 + size_t(i) * 8, 8);
        const uint32_t q[3] = {uint32_t(v >> 8) & 0xFFFFFF, uint32_t(v & 0xFF) | (uint32_t(v >> 32) & 0xFFFF) << 8, uint32_t(v >> 48)};
        for (int a = 0; a < 3; ++a) at[i * 3 + a] = float(double(h[a]) + double(q[a]) * double(h[3 + a]));
    }
}
void pack(const std::vector<float>& at, uint32_t n, uint8_t* b) {
    const double most[3] = {16777215.0, 16777215.0, 65535.0};
    float h[6];
    for (int a = 0; a < 3; ++a) {
        float lo = 1e9f, hi = -1e9f;
        for (uint32_t i = 0; i < n; ++i) lo = std::min(lo, at[i * 3 + a]), hi = std::max(hi, at[i * 3 + a]);
        h[a] = lo, h[3 + a] = float(std::max(1e-6, double(hi) - double(lo)) / most[a]);
    }
    memcpy(b + 4, h, 24);
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t q[3];
        for (int a = 0; a < 3; ++a) q[a] = uint64_t(std::min(most[a], std::max(0.0, std::floor((double(at[i * 3 + a]) - double(h[a])) / double(h[3 + a]) + 0.5))));
        const uint64_t v = q[0] << 8 | (q[1] & 0xFF) | (q[1] >> 8) << 32 | q[2] << 48;
        memcpy(b + 0x20 + size_t(i) * 8, &v, 8);
    }
}
bool take(int w, int l, const uint8_t* b) {  // the game's own buffer, if that's what it is
    Shape& k = g_shape[w][l];
    if (hashOf(b, 0x20 + size_t(k.n) * 8) != k.hash) return false;
    k.own.assign(b, b + k.len), k.at.resize(size_t(k.n) * 3);
    unpack(k.own.data(), k.n, k.at.data());
    return true;
}
void findKept() {
    char v[40] = {};
    uint64_t magic = 0;
    if (GetEnvironmentVariableA(kKeptEnv, v, sizeof v)) {
        const auto a = uintptr_t(_strtoui64(v, nullptr, 16));
        if (a && rd(a, magic) && magic == kKeptMagic) g_kept = reinterpret_cast<uint8_t*>(a);
    }
    if (!g_kept) {
        g_kept = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000 + 8 * kKeptEach, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));  // (never freed)
        if (!g_kept) return;
        reinterpret_cast<Kept*>(g_kept)->magic = kKeptMagic;
        snprintf(v, sizeof v, "%llx", (unsigned long long)uintptr_t(g_kept));
        SetEnvironmentVariableA(kKeptEnv, v);
        return;
    }
    for (int w = 0; w < 2; ++w)
        for (int l = 0; l < 4; ++l)
            if (reinterpret_cast<Kept*>(g_kept)->there[w][l]) take(w, l, g_kept + 0x1000 + size_t(w * 4 + l) * kKeptEach);
}
bool capture(int w, int l, uintptr_t a) {  // a: one of the game's, untouched
    Shape& k = g_shape[w][l];
    if (!k.own.empty()) return true;
    std::vector<uint8_t> b(k.len);
    if (!peek(a, b.data(), b.size()) || !take(w, l, b.data())) return false;
    if (g_kept) memcpy(g_kept + 0x1000 + size_t(w * 4 + l) * kKeptEach, b.data(), b.size()), reinterpret_cast<Kept*>(g_kept)->there[w][l] = 1;
    return true;
}
bool load() {
    if (g_loaded) return g_loaded > 0;
    g_loaded = -1;
    std::ifstream f(g_dir + "faces.bin", std::ios::binary);
    char id[8] = {};
    if (!f.read(id, 8) || memcmp(id, "WSFACE02", 8) != 0) return logf("face: faces.bin isn't there: faces keep their own shape"), false;
    for (int w = 0; w < 2; ++w)
        for (Shape& k : g_shape[w]) {
            uint32_t len[2] = {};
            uint64_t tell[2] = {};
            if (!f.read(reinterpret_cast<char*>(len), 8) || !f.read(reinterpret_cast<char*>(tell), 16) || len[0] < 0x28 || len[0] > kKeptEach || len[1] == 0 || len[1] > (len[0] - 0x20) / 8) return logf("face: faces.bin is damaged"), false;
            k.len = len[0], k.n = len[1], k.first = tell[0], k.hash = tell[1], k.fat.resize(size_t(k.n) * 9);
            if (!f.read(reinterpret_cast<char*>(k.fat.data()), std::streamsize(k.fat.size() * 2))) return logf("face: faces.bin is damaged"), false;
        }
    findKept();
    g_loaded = 1;
    return true;
}
std::vector<uint8_t> shaped(int w, int l, const Face& f) {
    const Shape& k = g_shape[w][l];
    std::vector<uint8_t> b = k.own;
    if (f[0] == 0 && f[1] == 0 && f[2] == 0) return b;
    std::vector<float> at = k.at;
    for (int p = 0; p < NF; ++p)
        for (size_t i = 0; i < at.size(); ++i) at[i] += f[p] * 0.01f * 1e-6f * float(k.fat[size_t(p) * at.size() + i]);
    pack(at, k.n, b.data());
    const uint32_t mark = kOurs | uint32_t(w) << 4 | uint32_t(l);
    memcpy(b.data() + 0x1C, &mark, 4);
    return b;
}
// The game's store of loaded faces: +0x20 a pointer for each file it knows (0: not loaded), +0x70 their number; a face: +0x88
// its buffer. Looked through every two seconds, the ones found more often.
constexpr uint32_t kStore = 0x0875A098;
struct Seen { uint32_t index; uintptr_t at; int w, l; Face is{}; bool ours; };
std::vector<Seen> g_seen;
double g_lookAt = 0, g_nextAt = 0;
bool whose(uintptr_t a, int* w, int* l, bool* ours) {
    uint32_t one = 0, mark = 0;
    uint64_t v = 0;
    if (!rd(a, one) || one != 1 || !rd(a + 0x1C, mark)) return false;
    if ((mark & 0xFFFFFF00u) == kOurs && (mark >> 4 & 15) < 2 && (mark & 15) < 4) return *w = int(mark >> 4 & 15), *l = int(mark & 15), *ours = true;
    if (mark != 0 || !rd(a + 0x20, v)) return false;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 4; ++j)
            if (g_shape[i][j].first == v) return *w = i, *l = j, *ours = false, true;
    return false;
}
bool write(uintptr_t a, const std::vector<uint8_t>& b) {
    __try {
        memcpy(reinterpret_cast<void*>(a), b.data(), b.size());
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void tick(bool off = false) {
    if (!off && g_now < g_nextAt) return;
    g_nextAt = g_now + 0.25;
    if (g_loaded < 0 || !load()) return;
    uintptr_t slots = 0;
    uint32_t count = 0;
    if (!rd(g_base + kStore + 0x20, slots) || !slots || !rd(g_base + kStore + 0x70, count) || count == 0 || count > 20000) return;
    if (g_now >= g_lookAt) {
        g_lookAt = g_now + 2.0;
        std::vector<Seen> now;
        for (uint32_t i = 0; i < count; ++i) {
            uintptr_t o = 0, a = 0;
            Seen e{i, 0, 0, 0, {}, false};
            if (!rd(slots + size_t(i) * 8, o) || !o || !rd(o + 0x88, a) || a < 0x10000 || !whose(a, &e.w, &e.l, &e.ours)) continue;
            e.at = a;
            e.is = {-1000.f, 0, 0};  // not known: as it may be from before a reload
            for (const Seen& was : g_seen) if (was.index == i && was.at == a && was.ours == e.ours) e.is = was.is;
            if (!e.ours) e.is = Face{};
            now.push_back(e);
        }
        if (now.size() != g_seen.size()) logf("face: %d of Jason's and Lucia's face files loaded", int(now.size()));
        g_seen = now;
    }
    for (Seen& e : g_seen) {
        const Face want = off || !g_enabled ? Face{} : cfit::stageFace(e.w, shownStage(e.w));
        uintptr_t o = 0, a = 0;
        int w = 0, l = 0;
        bool ours = false;
        if (!rd(slots + size_t(e.index) * 8, o) || !o || !rd(o + 0x88, a) || a != e.at || !whose(a, &w, &l, &ours) || w != e.w || l != e.l) { g_lookAt = 0; continue; }
        if (ours != e.ours) e.is = ours ? Face{-1000.f, 0, 0} : Face{}, e.ours = ours;  // loaded anew in the same place
        if (std::fabs(want[0] - e.is[0]) < 0.05f && std::fabs(want[1] - e.is[1]) < 0.05f && std::fabs(want[2] - e.is[2]) < 0.05f) continue;
        if (g_shape[e.w][e.l].own.empty() && (ours || !capture(e.w, e.l, a))) {
            static bool said = false;
            if (!said) said = true, logf("face: %s's face (detail %d) isn't the game's own as known: left alone", whoName(e.w), e.l);
            continue;
        }
        if (!install()) { g_loaded = -1; return; }
        const std::vector<uint8_t> b = shaped(e.w, e.l, want);
        if (!write(a, b)) continue;
        sendAgain(a, uint32_t(b.size()));
        e.is = want, e.ours = want[0] != 0 || want[1] != 0 || want[2] != 0;
        if (e.l == 0) logf("%s's face: cheeks %.0f%%, jaw %.0f%%, chin %.0f%%", whoName(e.w), want[0], want[1], want[2]);
    }
}
void remove() {
    if (!g_in) return;
    for (int i = 0; i < 200 && g_in; ++i) g_in = !patchQuiet(reinterpret_cast<uint8_t*>(g_base + kBehind), kSig, 16);
}
}  // namespace face

void clothesRows();
void editTick(int who);
void stuffPageTick();
bool g_hookTried = false, g_attrTried = false;
DWORD g_tickThread = 0;  // the game's script thread
// What Lucia wears: looked at on every tick in a cutscene or the montage, else now and then, to know what it was.
void outfitTick(int who, uintptr_t ped) {
    static uintptr_t lastPed = 0;
    static uint64_t last = 0;
    static double nextAt = 0;
    if (who != LUCIA) { g_cutscene = false, lastPed = 0; return; }
    const bool cut = vh::invoke<BOOL>(0x5729033625EDA6F2ull) != 0;  // ANIMSCENE::_IS_CUTSCENE_PLAYING
    if (cut && !g_cutscene) g_cutAt = g_now;
    g_cutscene = cut;
    if (!g_cutscene && !g_story.on && !g_mont.on && g_now < nextAt) return;
    nextAt = g_now + 0.5;
    static int lastScene = kNoScene;
    uint64_t sum = 0, clothes = 0;
    for (const auto& w : cfit::wornBy(ped)) {
        const uint64_t v = (uint64_t(w.cat) << 32 | w.item) * 0x9E3779B97F4A7C15ull ^ w.item;  // in any order
        if (w.cat != kBodyKit) sum += v;
        if (std::find(std::begin(kMontCats), std::end(kMontCats), w.cat) != std::end(kMontCats)) clothes += v;
    }
    if (!sum) return;
    const int scene = montScene(clothes);
    if (ped == lastPed ? sum != last : scene != kNoScene && scene != lastScene) storyOutfit(scene);
    lastPed = ped, last = sum, lastScene = scene;
}
void tick(void*, double dt) {
    g_tickThread = GetCurrentThreadId();
    menuTickOver();
    g_now += dt;
    static double saveAt = 0;
    if (g_dirty && g_now >= saveAt) {
        saveState();
        saveAt = g_now + 2.0;
    }
    if (!gameOk()) return;
    if (g_evLockInit) takeSaveEvents();
    if (!g_hookTried) {
        g_hookTried = true;
        if (hookSetter()) logf("body values go in as the game writes them (setter hooked)");
        else logf("setter hook failed: body values are put back after the game writes them");
        if (!hookRow()) logf("pause menu: game+%X isn't what 1.0.2.1 has: Body Fat stays the game's", kRowField);
        if (!hookMakeText()) logf("the page's weight: game+%X isn't what 1.0.2.1 has: the pause menu shows the game's weight", kMakeText);
    }
    struct Publish {  // whatever way the tick ends, the hook gets the values held now (none when nothing is held)
        ~Publish() {
            if (g_setHooked) publishSubs(!g_enabled);
            leaveStages();
        }
    } publish;

    Ped me;
    const int who = playedWho(me);
    const uintptr_t ped = who >= 0 ? guardedResolve(me.a, me.b) : 0;
    if (ped != g_main.ped || who != g_pedWho) {
        if (g_main.ped && ped == g_main.ped) restoreHold(g_main, storeOf(g_main.ped));
        // a new played ped (after the world reloaded, the ped may be gone for a while in between)
        static uintptr_t lastPed = 0;
        if (ped && ped != lastPed) pedChanged(), lastPed = ped;
        // the peds may live on as the other character (or come back as the played one) with our values on them
        for (auto* v : {&g_twins, &g_others}) {
            for (auto& t : *v) if (!t.written.empty()) g_parked.push_back(t);
            v->clear();
        }
        if (g_main.ped && !g_main.written.empty()) g_parked.push_back(g_main);
        if (g_parked.size() > 16) g_parked.erase(g_parked.begin(), g_parked.end() - 16);
        g_main = Hold{};
        g_main.ped = ped;
        g_main.model = modelRecord(ped);
        if (who >= 0 && g_main.model) g_model[who] = g_main.model;
        g_twinScanAt = 0;
        g_pedWho = who;
    }
    editTick(who >= 0 && ped ? who : -1);
    stuffPageTick();
    if (who < 0 || !ped) {
        quickOff();
        cfit::tick({});
        if (g_setHooked) drainSetLog();
        liveTick(-1);
        return;
    }
    if (!g_attrTried) {
        g_attrTried = true;
        if (hookAttrThunk()) logf("fat level report hooked (game+%X)", kAttrThunk);
        else logf("fat level report: game+%X isn't what 1.0.2.1 has: a loss can't take the added stages first", kAttrThunk);
    }
    if (g_attrHooked) drainAttr();
    weightTick();
    drainWeights();
    rowTick();
    outfitTick(who, ped);
    phaseTick();
    for (int w : {JASON, LUCIA}) muscleTick(w);
    liveTick(who);
    calTick();
    stuffTick();
    levelTick(who);
    healthTick();
    strengthTick(who);
    rewordTick(who);
    skinTick(who, ped);
    gymTick();
    quickTick();
    namesTick(who);
    const uintptr_t store = storeOf(ped);
    g_main.store = store;
    Vec now;
    if (!store || !readDofs(store, now)) return;
    if (g_main.own.empty() && adopt(g_main, who, now)) logf("%s: the body was ours already", whoName(who));
    {
        bool changed = g_setHooked && drainSetLog();
        changed = syncOwn(g_main, now) || changed;
        freshOwn(g_main, who, now);
        static double classifyAt = -1;
        if (changed) {
            classifyAt = g_now + 1.5;  // the game blends to a new body over a second or so: read it once it holds
        }
        if (classifyAt > 0 && g_now >= classifyAt) {
            classifyAt = -1;
            classify(who);
        }
    }

    face::tick();
    if (!g_enabled) {
        cfit::tick({});
        restoreHold(g_main, store);
        for (auto& t : g_twins) restoreHold(t, storeOf(t.ped));
        for (auto& t : g_others) restoreHold(t, modelRecord(t.ped) == t.model ? storeOf(t.ped) : 0);
        g_others.clear();
        g_parked.clear();
        return;
    }
    const int stage = shownStage(who);
    applyHold(g_main, store, now, targets(who, stage, g_main.own, cfit::loveOf(ped), shownMuscle(who), ped));

    static double forcedAt = -1;
    if (g_otherBuild && g_now - forcedAt > 0.25) {  // the game just dressed another body: look for a twin now
        g_twinScanAt = 0;
        forcedAt = g_now;
    }
    g_otherBuild = false;
    scanTwins();
    for (auto& t : g_twins) {
        const uintptr_t ts = storeOf(t.ped);
        t.store = ts;
        Vec tn;
        if (!ts || !readDofs(ts, tn)) continue;
        syncOwn(t, tn);
        freshOwn(t, who, tn);
        applyHold(t, ts, tn, targets(who, stage, t.own, cfit::loveOf(t.ped), shownMuscle(who), t.ped));
    }
    // The other character: its body is compared a few times a second only (the setter hook puts our values in as the game
    // writes them), but that it is still there every time, as the hook goes by the store's address.
    const int other = 1 - who, otherStage = shownStage(other);
    const bool look = g_now >= g_otherAt;
    if (look) g_otherAt = g_now + 0.25;
    for (auto it = g_others.begin(); it != g_others.end();) {
        Hold& t = *it;
        const uintptr_t ts = modelRecord(t.ped) == t.model ? storeOf(t.ped) : 0;
        if (!ts) {
            logf("%s's ped %llX gone", whoName(other), (unsigned long long)t.ped);
            it = g_others.erase(it);
            continue;
        }
        ++it;
        if (!look && ts == t.store) continue;
        t.store = ts;
        Vec tn;
        if (!readDofs(ts, tn)) continue;
        syncOwn(t, tn);
        freshOwn(t, other, tn);
        applyHold(t, ts, tn, targets(other, otherStage, t.own, cfit::loveOf(t.ped), shownMuscle(other), t.ped));
    }
    {
        std::vector<cfit::Want> peds{{ped, who, stage}};
        for (auto& t : g_twins) peds.push_back({t.ped, who, stage});
        for (auto& t : g_others) peds.push_back({t.ped, other, otherStage});
        cfit::tick(peds);
        clothesRows();
    }
    if (g_fault) {
        logf("a game call faulted: Heavy Weight is off until restart");
        notifyf("Heavy Weight: a game call failed, switched off (ViceHook.log)");
        return;
    }
    // stage changes are only logged: the game's own notification and the Fitness app (stage names) show them
    if (!g_preview && !g_edit.on && stage >= 0 && stage != g_shownStage[who]) {
        logf("%s: stage %s (vanilla %d, extra %d)", whoName(who), kStageName[stage], g_st[who].vanilla, g_st[who].extra);
        g_shownStage[who] = stage;
    }
}

// ============================================================================================
//  Menu
// ============================================================================================
int menuWho() { return g_pedWho >= 0 ? g_pedWho : LUCIA; }
KeroItem g_previewItem = 0;

void txtWho(void*, char* o, uint32_t n) { snprintf(o, n, "%s", g_pedWho < 0 ? "not Jason or Lucia" : whoName(g_pedWho)); }
std::string plusText(const char* vanilla, int more) {  // " (vanilla High + 8)"
    return std::string(" (vanilla ") + vanilla + (more ? (more > 0 ? " + " : " - ") + std::to_string(std::abs(more)) : "") + ")";
}
void txtStage(void*, char* o, uint32_t n) {
    const int w = menuWho(), s = stageOf(w);
    if (s < 0) snprintf(o, n, "waiting for the game's level (load a save)");
    else snprintf(o, n, "%s%s", kStageName[s], plusText(kVanillaName[g_st[w].vanilla], s >= kStages ? kStages - 1 - s : s - g_st[w].vanilla).c_str());
}
void txtSlot(void*, char* o, uint32_t n) {
    if (g_loadedSlot < 0) snprintf(o, n, "none loaded yet");
    else snprintf(o, n, "slot %d", g_loadedSlot);
}

// Fat +1 / -1 and Muscle +1 / -1: through every level, the game's own set along with ours. While the story holds Lucia's fifth level
// (the buffed phase) she keeps it and ours go on from it; else the game's top is its Max.
bool stepFrom(int w, uint32_t* f) {  // the record and ours as they are now
    if (!recOk(w, f)) return notifyf("The Game Record isn't found yet"), false;
    if (f[3] != 0 || g_candidate >= 0) return notifyf("The game is changing the level itself: try again in a moment"), false;
    State& s = g_st[w];
    if (s.vanilla != int(f[2]) || s.muscle != int(f[5])) s.vanilla = int(f[2]), s.muscle = int(f[5]), g_dirty = true;
    return true;
}
bool stepGame(int w, int muscle, int fat) {  // fat -1: as it is, with our stages (a level given drops them)
    if (!setGameLevels(w, muscle, fat, true)) return false;
    g_st[w].muscle = muscle, g_dirty = true;
    if (fat >= 0) g_st[w].vanilla = fat;
    return true;
}
void stepFat(int by) {
    const int w = menuWho();
    State& s = g_st[w];
    uint32_t f[6];
    if (!stepFrom(w, f)) return;
    const int was = stageOf(w), to = stageOrder(std::max(0, std::min(kAllStages - 1, stagePlace(was) + by)));
    const int own = gameLevel(to), extra = to >= kStages ? kStages - 1 - to : to - own;
    if (to == was) return notifyf("%s: Fat %s is the %s", whoName(w), kStageName[to], by > 0 ? "highest" : "lowest");
    if (f[5] > 3 && missionHolds(w)) return notifyf("In the story's muscle phase Fat stays at Low 4 (see Unlock Weight Gain After Making Gainz)");
    if (own != int(f[2])) {
        const bool fifth = f[5] > 3;  // the game has no body for it with fat: its Max and ours
        const int mus = fifth ? std::max(1, s.mus) : s.mus;
        if (!stepGame(w, std::min(3, int(f[5])), own)) return;
        s.mus = mus;
    }
    s.extra = extra, g_dirty = true, g_skinAt = 0;
    logf("%s: fat stage by hand: %s -> %s (game's %s, extra %d)", whoName(w), kStageName[was], kStageName[to], kVanillaName[own], extra);
    notifyf("%s: Fat %s", whoName(w), kStageName[to]);
}
void onGain(void*) { stepFat(1); }
void onLose(void*) { stepFat(-1); }
void onResetExtra(void*) { g_st[menuWho()].extra = g_st[menuWho()].mus = 0, g_dirty = true; }
void onEnabled(void*, int32_t v) { g_enabled = v != 0; }
void onNames(void*, int32_t v) { g_namesOn = v != 0; }
void onUnlock(void*, int32_t v) { g_unlock = v != 0, g_phaseAt = 0; }
void txtMuscle(void*, char* o, uint32_t n) {
    const int w = menuWho();
    const State& s = g_st[w];
    static const char* const kMus[5] = {"Low", "Medium", "High", "Max", "Enhanced"};
    const int own = std::max(0, std::min(4, s.muscle));
    snprintf(o, n, "%s%s", muscleText(w).c_str(), plusText(kMus[own], muscleLevel(w) - own - 1).c_str());
}
void stepMuscle(int by) {
    const int w = menuWho();
    State& s = g_st[w];
    uint32_t f[6];
    if (!stepFrom(w, f)) return;
    const int was = muscleLevel(w), to = std::max(1, std::min(topStage(w), was + by));
    if (to == was) return notifyf("%s: Muscle Level %d is the %s", whoName(w), to, by > 0 ? "highest" : "lowest");
    const bool fifth = f[5] > 3 ? storyEnhanced(w) : w == LUCIA && missionHolds(w) && f[2] == 0 && s.extra <= 0;
    if (f[5] > 3 && to < 5 && missionHolds(w)) return notifyf("In the story's muscle phase the game keeps her at Level 5 or higher");
    const int own = to < 5 ? to - 1 : fifth ? 4 : 3, mus = to > (own > 3 ? 5 : 4) ? to - 4 : 0;
    if (own != int(f[5]) && !stepGame(w, own, -1)) return;
    s.mus = mus, g_dirty = true, g_skinAt = 0;
    if (skinPending(g_rec[w].S, false) == 1) g_pendOurs[w] = true;  // by hand: no waiting for the wardrobe
    logf("%s: muscle level by hand: %d -> %d (game's %d, ours %d)", whoName(w), was, to, own + 1, mus);
    notifyf("%s: Muscle Level %d", whoName(w), to);
}
void onMuscleGain(void*) { stepMuscle(1); }
void onMuscleLose(void*) { stepMuscle(-1); }
void onPreview(void*, int32_t v) { g_preview = v != 0, g_skinAt = 0; }
void onFit(void*, int32_t v) { cfit::g_on = v != 0; }
void txtFit(void*, char* o, uint32_t n) {
    if (!cfit::g_why.empty()) return (void)snprintf(o, n, "off: %s", cfit::g_why.c_str());
    if (cfit::g_fault.load()) return (void)snprintf(o, n, "off after a fault (restart)");
    const float* w = cfit::g_want;
    if (w[0] < 0) return (void)snprintf(o, n, cfit::g_on ? "none at this stage" : "switched off");
    snprintf(o, n, "off the body %.1f mm, skin in %.1f mm, shoulders %+.1f cm, arms out %.0f deg", cfit::g_moved.load() * 1000.f, cfit::g_sunk.load() * 1000.f, w[1], w[2]);
}
void onBelly(void*, int on) {
    if (cfit::g_bellyOn != (on != 0)) cfit::g_bellyOn = on != 0, ++cfit::g_version;
}
void onHips(void*, int on) {
    if (cfit::g_hipsOn != (on != 0)) cfit::g_hipsOn = on != 0, ++cfit::g_version;
}
// The Clothes page: a name, a size and (not for the bra) a belly row per layer, for what is worn now.
struct SlotRows { KeroItem head = 0, name = 0, size = 0, belly = 0, under = 0, chest = 0, butt = 0, hips = 0, love = 0, arms = 0; std::string shown; int version = -1; int visible = -1; };
SlotRows g_rows[cfit::LAYERS];
bool g_filling = false;  // the rows are set by the mod, not by the user
int slotIn(void* u) { return int(reinterpret_cast<intptr_t>(u)); }
void txtGarment(void* u, char* o, uint32_t n) {
    const int l = slotIn(u);
    const cfit::Dressed& d = cfit::g_dressed;
    if (d.owner[l].empty()) return (void)snprintf(o, n, "not known");
    snprintf(o, n, "%s%s%s", cfit::garmentOf(d.owner[l]).c_str(), d.others[l].empty() ? "" : " with ", d.others[l].c_str());
}
void setFit(int l, float v, float cfit::Fit::*which, float most) {
    const std::string& m = cfit::g_dressed.owner[l];
    if (g_filling || m.empty() || !std::isfinite(v) || std::fabs(cfit::fitOf(m).*which - v) < 0.01f) return;
    cfit::g_fits[cfit::garmentOf(m)].*which = std::min(most, std::max(0.f, v));
    cfit::g_fitsDirty = true, ++cfit::g_version;
}
void onGarmentSize(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::size, 10.f); }
void onGarmentBelly(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::belly, 15.f); }
void onGarmentUnder(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::under, cfit::kUnderMost); }
void onGarmentChest(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::chest, cfit::kUnderMost); }
void onGarmentButt(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::butt, cfit::kUnderMost); }
void onGarmentHips(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::hips, cfit::kUnderMost); }
void onGarmentLove(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::love, 100.f); }
void onGarmentArms(void* u, float v) { setFit(slotIn(u), v, &cfit::Fit::arms, cfit::kUnderMost); }
void onGarmentReset(void*) {
    for (const std::string& m : cfit::g_dressed.owner)
        if (!m.empty() && cfit::g_fits.erase(cfit::garmentOf(m))) cfit::g_fitsDirty = true;
    ++cfit::g_version;
}
// On the tick: the rows follow what is worn; sizes are saved a moment after the last change.
void clothesRows() {
    const cfit::Dressed& d = cfit::g_dressed;
    g_filling = true;
    for (int l = 0; l < cfit::LAYERS; ++l) {
        SlotRows& s = g_rows[l];
        // a dress fills both layers: one set of rows does for it
        const bool twice = l == cfit::BOTTOM && !d.owner[l].empty() && cfit::garmentOf(d.owner[l]) == cfit::garmentOf(d.owner[cfit::TOP]);
        const int vis = d.has[l] && !d.owner[l].empty() && !twice;
        if (vis != s.visible) {
            s.visible = vis;
            for (KeroItem i : {s.head, s.name, s.under, s.chest, s.butt, s.hips, s.love, s.arms, s.size, s.belly})
                if (i) g_api->item_set_visible(C(), i, vis);
        }
        if (vis && (s.shown != d.owner[l] || s.version != cfit::g_version)) {
            s.shown = d.owner[l], s.version = cfit::g_version;
            const cfit::Fit f = cfit::fitOf(d.owner[l]);
            g_api->item_set_float(C(), s.size, f.size);
            if (s.belly) g_api->item_set_float(C(), s.belly, f.belly), g_api->item_set_float(C(), s.under, f.under);
            if (s.chest) g_api->item_set_float(C(), s.chest, f.chest);
            if (s.arms) g_api->item_set_float(C(), s.arms, f.arms);
            if (s.butt) g_api->item_set_float(C(), s.butt, f.butt), g_api->item_set_float(C(), s.hips, f.hips), g_api->item_set_float(C(), s.love, f.love);
        }
    }
    g_filling = false;
    static double saveAt = 0;
    static int seen = 0;
    if (seen != cfit::g_version) seen = cfit::g_version, saveAt = g_now + 2.0;
    if (cfit::g_fitsDirty && g_now >= saveAt) cfit::saveFits(), saveAt = g_now + 2.0;
}
// ---- Edit Max Fat, Edit Max Muscles ----------------------------------------------------------------------------------------------------
// The body at Max of the character played: one page, and pages of sliders by part of the body.
// Kerosene says nothing of a page being opened or left, but asks for the text of the rows it draws: each of these pages has such a
// row where it is always in view, and that is how the body knows to follow the sliders (g_edit), and when to stop and save.
void shapesChanged() { ++cfit::g_version, publishWeights(); }
struct Slider { std::string key; KeroItem item; bool whole; int set; int list = -1; };  // list: the value of its first entry
constexpr int kParts = 8;
const char* const kPartName[kParts] = {"Chest", "Belly and Waist", "Hips and Butt", "Legs", "Arms and Shoulders", "Back and Neck", "Face", "Pose, Physics and Weight"};
// Two parts to a page, each under a heading: Kerosene gives an addon 32 pages and drops what is made after that.
const char* partPageName(int part, int set) {
    static const char* const kName[kParts / 2] = {"Chest, Belly and Waist", "Hips, Butt and Legs", "Arms, Shoulders, Back and Neck", "Face, Pose, Physics and Weight"};
    return set == LEAN && part / 2 == 3 ? "Face and Weight" : kName[part / 2];
}
struct PartRow { int part; const char* key; const char* label; };
const PartRow kPartRows[] = {  // the labels of Kerosene's Body Shape
    {0, "chest_fat", "Chest Fat"}, {0, "chest_muscle", "Chest Muscle"}, {0, "breast_size", "Breast Size"}, {0, "breast_height", "Breast Height"},
    {0, "breast_spacing", "Breast Spacing"}, {0, "breast_round", "Breast Roundness"}, {0, "cleavage", "Cleavage"}, {0, "chest_height", "Chest Height"},
    {1, "belly_fat", "Belly Fat"}, {1, "belly_muscle", "Belly Muscle"}, {1, "belly_round", "Belly Roundness"}, {1, "love_handles", "Love Handles"},
    {1, "love_handles_muscle", "Love Handles Muscle"},
    {2, "hip_fat", "Hip Fat"}, {2, "hip_muscle", "Hip Muscle"}, {2, "hip_width", "Hip Width"}, {2, "hip_height", "Hip Height"}, {2, "butt_fat", "Butt Fat"},
    {2, "butt_muscle", "Butt Muscle"}, {2, "butt_size", "Butt Size"},
    {3, "thigh_fat", "Thigh Fat"}, {3, "thigh_muscle", "Thigh Muscle"}, {3, "calf_fat", "Calf Fat"}, {3, "calf_muscle", "Calf Muscle"},
    {4, "shoulder_fat", "Shoulder Fat"}, {4, "shoulder_muscle", "Shoulder Muscle"}, {4, "upper_arm_fat", "Upper Arm Fat"}, {4, "upper_arm_muscle", "Upper Arm Muscle"},
    {4, "biceps", "Biceps"}, {4, "triceps", "Triceps"}, {4, "forearm_fat", "Forearm Fat"}, {4, "forearm_muscle", "Forearm Muscle"},
    {5, "back_fat", "Back Fat"}, {5, "back_muscle", "Back Muscle"}, {5, "neck_fat", "Neck Fat"}, {5, "neck_muscle", "Neck Muscle"}};
KeroItem g_lessFat = 0, g_skinRow[5] = {};
KeroMenu g_bodyPage[SETS] = {}, g_partPage[SETS][kParts] = {}, g_defaultsPage[SETS] = {};  // the fat's, the muscles'
std::vector<KeroItem> g_bodyRows;  // those there is no use for without a body
std::vector<Slider> g_sliders;
std::vector<Default> g_defaults[SETS];
int g_pagesWho = -2;        // whose body the pages show; -1 nobody's, -2 to be made anew
double g_bodySaveAt = 0;    // when changes are written, at the latest
std::string stageText(int stage) { return std::to_string(stagePlace(stage) + 1) + " - " + kStageName[stage]; }

float sliderVal(const Vals& v, const std::string& key) {
    if (key == "physics.belly_soft" || key == "physics.belly_rest") return valOf(v, key, 50.f);
    if (key == "fit.arm_gap") return valOf(v, key, kGapOff);
    if (key.compare(0, 5, "skin.") == 0) return skinVal(v, key.c_str());
    if (key == "fit.arm_gap_no_muscle") return valOf(v, key, valOf(v, "fit.arm_gap", kGapOff));
    return valOf(v, key);
}
void fillSliders() {
    if (g_edit.who < 0) return;
    g_filling = true;
    for (const Slider& s : g_sliders) {
        if (s.set != g_edit.set) continue;
        const float v = sliderVal(bodyOf(g_edit.set, g_edit.who).v, s.key);
        if (s.list >= 0) g_api->item_set_list(C(), s.item, int(std::lround(v)) - s.list);
        else if (s.whole) g_api->item_set_int(C(), s.item, int(std::lround(v)));
        else g_api->item_set_float(C(), s.item, v);
    }
    g_filling = false;
}
void saveNow() {
    for (int set : {FAT, MUSCLE, LEAN})
        for (int w = 0; w < 2; ++w) if (dirtyOf(set, w)) saveBody(w, set);
}
void changed() {
    const int w = g_edit.who, set = g_edit.set;
    Body& b = bodyOf(set, w);
    b.s = compile(b.v, w);
    if (!dirtyOf(set, w)) dirtyOf(set, w) = true, g_bodySaveAt = g_now + 5.0;
    shapesChanged();
}
void editEnd() {
    if (g_edit.on) logf("editor: %s's body closed", whoName(g_edit.who)), g_edit.on = false, g_skinAt = 0, ++cfit::g_version;
    saveNow();
}
// One of the pages is in view. False: there is no body to change.
bool editBeat(int set) {
    const int w = g_pagesWho;
    if (w < 0 || w != g_pedWho || !bodyOf(set, w).s.ok) return false;
    if (g_edit.on && g_edit.set != set) editEnd();
    if (!g_edit.on || g_edit.who != w) {
        g_edit.was = bodyOf(set, w).v;
        g_edit.on = true, g_edit.who = w, g_edit.set = set, g_skinAt = 0;
        logf("editor: %s's %s opened", whoName(w), kSetName[set]);
        ++cfit::g_version;
        fillSliders();
    }
    g_edit.beat = g_now;
    return true;
}
void txtBody(void* u, char* o, uint32_t n) {
    const int set = slotIn(u);
    if (!editBeat(set)) snprintf(o, n, g_pagesWho < 0 ? "play as Jason or Lucia" : "none: defaults missing");
    else if (!g_enabled) snprintf(o, n, "none: Enabled is off");
    else if (set != MUSCLE) snprintf(o, n, "%s at %s", whoName(g_edit.who), stageText(set == LEAN ? kLowest : kStages - 1).c_str());
    else snprintf(o, n, "%s, muscles at Max on %s", whoName(g_edit.who), shownStage(g_edit.who) < 0 ? "the fat now" : kStageName[shownStage(g_edit.who)]);
}
void txtHeading(void* u, char* o, uint32_t n) { editBeat(slotIn(u)), snprintf(o, n, "%s", ""); }
void slide(void* u, float v) {
    const size_t i = size_t(slotIn(u));
    if (g_filling || i >= g_sliders.size() || !std::isfinite(v) || !editBeat(g_sliders[i].set)) return;
    Vals& to = bodyOf(g_edit.set, g_edit.who).v;
    const std::string& key = g_sliders[i].key;
    if (g_sliders[i].list > 0) v += float(g_sliders[i].list);
    if (g_sliders[i].list >= 0) g_skinAt = 0;
    if (key.compare(0, 11, "fit.arm_gap") == 0)  // each a row of its own from now on: one no longer stands for both
        for (const char* k : {"fit.arm_gap_no_muscle", "fit.arm_gap"}) to[k] = sliderVal(to, k);
    to[key] = v;
    const bool skin = key.compare(0, 9, "skin.fat_") == 0;
    if (skin)  // the second change stays above the first: it is moved along
        for (const char* k : {"skin.fat_map2", "skin.fat_from2"}) to[k] = skinVal(to, k);
    changed();
    if (skin) fillSliders();
}
void onSlideInt(void* u, int32_t v) { slide(u, float(v)); }
void onSlideFloat(void* u, float v) { slide(u, v); }
void onUndo(void* u) {
    if (!editBeat(slotIn(u))) return;
    bodyOf(g_edit.set, g_edit.who).v = g_edit.was;
    changed();
    fillSliders();
    notifyf("Back to how it was when you opened it");
}
void onLoadDefault(void* u) {
    const int set = slotIn(u) / 1000;
    const size_t i = size_t(slotIn(u) % 1000);
    if (set >= SETS || i >= g_defaults[set].size() || !editBeat(set)) return;
    bodyOf(set, g_edit.who).v = g_defaults[set][i].v;
    changed();
    fillSliders();
    notifyf("%s loaded", g_defaults[set][i].name.c_str());
}
// The pages of sliders: which a character has and how far each goes is their own.
void makeParts(int who, int set) {
    void* c = C();
    const bool mus = set == MUSCLE, lean = set == LEAN;
    KeroMenu* const pages = g_partPage[set];
    void* const which = reinterpret_cast<void*>(intptr_t(set));
    for (int i = 0; i < kParts; ++i) g_api->menu_clear(c, pages[i]);
    g_api->menu_clear(c, g_defaultsPage[set]);
    g_defaults[set].clear();
    if (who < 0) return;
    for (int i = 0; i < kParts; i += 2) g_api->add_info(c, pages[i], "Body Shown", "The body you are changing. It is saved when you go back.", txtBody, which);
    auto next = [] { return reinterpret_cast<void*>(intptr_t(g_sliders.size())); };
    // A part's heading: a text row without a text, as these pages scroll and one such row has to be in view (editBeat).
    int headed = -1;
    auto head = [&](int part) {
        if (part != headed) headed = part, g_api->add_info(c, pages[part], (std::string("---- ") + (lean && part == 7 ? "Pause Menu" : kPartName[part]) + " ----").c_str(), "", txtHeading, which);
    };
    auto whole = [&](int part, const std::string& key, const char* label, const char* desc, int lo, int hi, int step, const char* fmt) {
        head(part);
        const KeroItem i = g_api->add_int(c, pages[part], label, desc, std::min(hi, std::max(lo, 0)), lo, hi, step, fmt, onSlideInt, next());
        g_sliders.push_back({key, i, true, set});
    };
    auto fine = [&](int part, const std::string& key, const char* label, const char* desc, float hi, float step, const char* fmt) {
        head(part);
        const KeroItem i = g_api->add_float(c, pages[part], label, desc, 0.f, 0.f, hi, step, fmt, onSlideFloat, next());
        g_sliders.push_back({key, i, false, set});
    };
    for (const PartRow& r : kPartRows)
        for (const Control& k : kControls) {
            if (strcmp(k.key, r.key) || !hasControl(who, k)) continue;
            int lo, hi;
            controlRange(who, k, lo, hi);
            if (mus || lean) lo = -100;
            whole(r.part, std::string("body.") + r.key, r.label,
                  lean ? "On top of what the character has at the game's Low. 0: as there, below 0: less." :
                  mus ? (k.kind == K_MUSCLE ? "On top of the game's muscle Level 4. 0: none added." : "On top of what the fat stage gives. 0: not changed by the muscles.")
                      : (k.kind == K_MUSCLE ? "On top of the muscle the character has now. 0: none added." : "0: the character's own size."), lo, hi, 1, "%d%%");
        }
    if (lean) {
        whole(6, "face.cheeks", "Cheeks", "Fuller cheeks, below 0 leaner.", -100, 200, 1, "%d%%");
        whole(6, "face.jaw", "Jowls", "Fuller along the jaw, below 0 leaner.", -100, 200, 1, "%d%%");
        whole(6, "face.chin", "Double Chin", "Below the chin, below 0 leaner.", -100, 200, 1, "%d%%");
        whole(7, "stats.weight", "Weight", "The weight the pause menu shows at Min, in pounds. 0: the game's own number.", 0, 600, 1, "%d lb");
    } else {
    whole(6, "face.cheeks", "Cheeks", mus ? "Fuller cheeks, below 0 leaner, on top of the fat's." : "Fuller cheeks.", mus ? -100 : 0, 200, 1, "%d%%");
    whole(6, "face.jaw", "Jowls", mus ? "Fuller along the jaw, below 0 leaner, on top of the fat's." : "Fuller along the jaw.", mus ? -100 : 0, 200, 1, "%d%%");
    whole(6, "face.chin", "Double Chin", mus ? "Below the chin, on top of the fat's." : "Below the chin.", mus ? -100 : 0, 200, 1, "%d%%");
    fine(7, "fit.shoulder_w", "Shoulder Width", mus ? "Each shoulder further out, on top of the fat's. Needs Clothes Fit on." : "Each shoulder further out. Needs Clothes Fit on.", kShoulderMax, 0.25f, "%.2f cm");
    fine(7, "fit.arms_out", "Arms Out", mus ? "How much further the arms hang away from the body, on top of the fat's. Needs Clothes Fit on." : "How much further than usual the arms hang away from the body, at least. Needs Clothes Fit on.", kArmsOutMax, 0.5f, "%.1f deg");
    if (mus) {
        whole(7, "fit.arm_gap", "Arm Gap", "Room kept between an arm and the hip, butt and thigh. The wider of this and the fat's counts. -11: not asked for. Needs Arms Avoid Hips on.", int(kGapOff), 15, 1, "%d cm");
    } else {
        whole(7, "fit.arm_gap", "Arm Gap With Muscle", "Room kept between an arm and the hip, butt and thigh, at muscle Level 2 or higher. 0: they touch. Below 0: it may sink in. -11: never pushed.", int(kGapOff), 15, 1, "%d cm");
        whole(7, "fit.arm_gap_no_muscle", "Arm Gap Without Muscle", "The same at muscle Level 1. -11: never pushed. Both need Arms Avoid Hips on.", int(kGapOff), 15, 1, "%d cm");
    }
    whole(7, "physics.belly", "Belly Swing", mus ? "On top of the fat's. Needs Clothes Fit and Belly Physics on." : "How far the belly swings. Needs Clothes Fit and Belly Physics on.", 0, int(kBellyMax), 1, "%d%%");
    whole(7, "physics.belly_soft", "Belly Softness", mus ? "Higher: slower and softer. Only used at the game's own fat levels." : "Higher: slower and softer.", 0, 100, 1, "%d%%");
    whole(7, "physics.belly_rest", "Belly Settling", mus ? "Higher: it swings on for longer. Only used at the game's own fat levels." : "Higher: it swings on for longer.", 0, 100, 1, "%d%%");
    whole(7, "stats.weight", mus ? "Weight Added" : "Weight", mus ? "Pounds the muscles at Max add to the pause menu's weight; the levels between add their share." : "The weight the pause menu shows, in pounds. 0: the game's own number.", 0, mus ? 200 : 600, 1, "%d lb");
    }
    g_api->add_info(c, g_defaultsPage[set], "Body Shown", "Loading one replaces every slider. Undo Changes takes it back.", txtBody, which);
    g_defaults[set] = listDefaults(who, set);
    for (size_t i = 0; i < g_defaults[set].size(); ++i)
        g_api->add_action(c, g_defaultsPage[set], g_defaults[set][i].name.c_str(), mus ? "Makes these the muscles at Max." : lean ? "Makes this the body at Min." : "Makes this the body at Max.", onLoadDefault,
                          reinterpret_cast<void*>(intptr_t(set * 1000 + int(i))));
}
void txtSkin(void*, char* o, uint32_t n);
void makePages(void* c, KeroMenu page) {
    g_bodyRows.clear();
    for (int set : {FAT, MUSCLE, LEAN}) {
        const bool mus = set == MUSCLE, lean = set == LEAN;
        void* const which = reinterpret_cast<void*>(intptr_t(set));
        const KeroMenu top = g_bodyPage[set] = g_api->menu_create(c, mus ? "Heavy Weight Max Muscles" : lean ? "Heavy Weight Min Fat" : "Heavy Weight Max Fat");
        g_api->add_link(c, page, mus ? "Edit Max Muscles" : lean ? "Edit Min Fat" : "Edit Max Fat", lean ? "Make the body at Min yourself, the thinnest. Low 3 to Low 1 grow evenly towards it from the game's Low (Low 4)." : mus ? "Make the muscles at Max yourself. The muscle levels grow evenly towards them: Lucia's from the game's level 5, Jason's from 4."
                                                                              : "Make the body at Max fat yourself. The stages below grow evenly towards it.", top);
        g_defaultsPage[set] = g_api->menu_create(c, "Load Preset");
        for (int i = 0; i < kParts; ++i)
            g_partPage[set][i] = i % 2 ? g_partPage[set][i - 1]
                                 : g_api->menu_create(c, (std::string(mus ? "Muscles: " : lean ? "Min Fat: " : "Fat: ") + partPageName(i, set)).c_str());
        g_api->add_info(c, top, "Body Shown", lean ? "While you are here, the character you play has the body at Min, whatever the stage. It is saved when you go back." : mus ? "While you are here, the character you play has the muscles at Max, on the fat it has (or that of Tools > Preview Fat). Saved when you go back."
                                                  : "While you are here, the character you play has the body at Max, whatever the stage. It is saved when you go back.", txtBody, which);
        g_bodyRows.push_back(g_api->add_link(c, top, "Load Preset", mus ? "Start from ready-made muscles." : lean ? "Start from a ready-made body, or from the game's own." : "Start from one of the ready-made bodies.", g_defaultsPage[set]));
        g_bodyRows.push_back(g_api->add_action(c, top, "Undo Changes", "Back to how this body was when you opened this page.", onUndo, which));
        if (mus) g_bodyRows.push_back(g_lessFat = g_api->add_int(c, top, "Replace Fat", "How much of your Max Fat body, and of the weight it adds, the muscles at Max take away. 0: none, 50: half of it stays, 100: only the game's own fat stays. "
                                                                   "The same for what your Min Fat body takes off below Low 4. Seen on those fat stages (Tools > Preview Fat).", 0, 0, 100, 1, "%d%%", onSlideInt, nullptr));
        if (mus) {
            const KeroMenu skin = g_api->menu_create(c, "Muscles: Skin Detail Texture");
            g_bodyRows.push_back(g_api->add_link(c, top, "Skin Detail Texture", "Which of the game's normal maps the added muscle levels get.", skin));
            g_api->add_info(c, skin, "Body Shown", "While you are here: the muscles at Max (Lucia's Level 11, Jason's 10). For the skin of another stage use Tools > Preview Muscles and Muscle Level.", txtBody, which);
            static const char* const kFrom[] = {"Level 5", "Level 6", "Level 7", "Level 8", "Level 9", "Level 10", "Level 11", "Never"};
            static const char* const kMap[] = {"Plain", "Muscle Level 2", "Muscle Level 3", "Muscle Level 4", "Muscle Level 5", "Level 5, Steroids"};
            g_skinRow[0] = g_api->add_list(c, skin, "Steroids Map From", "Without fat: added muscle levels have the skin of Level 5, and from this level on the one with steroids. Jason has neither: Level 4.", kFrom, 8, 4, onSlideInt, reinterpret_cast<void*>(intptr_t(1)));
            g_skinRow[1] = g_api->add_list(c, skin, "Muscle+Fat Map 1", "With fat (from Medium 1 on): the skin the muscles get from the level below on. Before it, the game's own for muscle Level 4 with fat.", kMap, 6, 3, onSlideInt, reinterpret_cast<void*>(intptr_t(2)));
            g_skinRow[2] = g_api->add_list(c, skin, "Muscle+Fat Map 1 From", "The muscle level from which on Map 1 is used.", kFrom, 8, 2, onSlideInt, reinterpret_cast<void*>(intptr_t(3)));
            g_skinRow[3] = g_api->add_list(c, skin, "Muscle+Fat Map 2", "The skin after that, from the level below on. Always at least one step stronger than Map 1.", kMap, 6, 4, onSlideInt, reinterpret_cast<void*>(intptr_t(4)));
            g_skinRow[4] = g_api->add_list(c, skin, "Muscle+Fat Map 2 From", "The muscle level from which on Map 2 is used. Always at least one level after Map 1.", kFrom, 8, 4, onSlideInt, reinterpret_cast<void*>(intptr_t(5)));
            g_api->add_info(c, skin, "Current Skin Texture", "The skin detail worn now.", txtSkin, nullptr);
        }
        for (int k = 0; k < kParts; k += 2) g_bodyRows.push_back(g_api->add_link(c, top, partPageName(k, set), "", g_partPage[set][k]));
    }
    g_pagesWho = -2, g_edit = Edit{};
}
// Every tick: whose pages they are, whether one is still open, and the saving.
void editTick(int who) {
    if (who != g_pagesWho) {
        editEnd();
        g_pagesWho = who;
        g_sliders.clear();
        g_sliders.push_back({"mix.less_fat", g_lessFat, true, MUSCLE});  // the first six: see makePages
        g_sliders.push_back({"skin.steroids_from", g_skinRow[0], true, MUSCLE, 5});
        g_sliders.push_back({"skin.fat_map", g_skinRow[1], true, MUSCLE, 0});
        g_sliders.push_back({"skin.fat_from", g_skinRow[2], true, MUSCLE, 5});
        g_sliders.push_back({"skin.fat_map2", g_skinRow[3], true, MUSCLE, 0});
        g_sliders.push_back({"skin.fat_from2", g_skinRow[4], true, MUSCLE, 5});
        for (int set : {FAT, MUSCLE, LEAN}) makeParts(who, set);
        for (KeroItem i : g_bodyRows) g_api->item_set_visible(C(), i, who >= 0 && g_body[who].s.ok ? 1 : 0);
    }
    if (g_edit.on && g_now - g_edit.beat > ((g_api->get_state(C()) & KEROSENE_STATE_MENU_OPEN) ? 1.0 : 0.3)) editEnd();
    if ((g_bodyDirty[0] || g_bodyDirty[1] || g_muscleDirty[0] || g_muscleDirty[1] || g_leanDirty[0] || g_leanDirty[1]) && g_now >= g_bodySaveAt) saveNow();
}
// ---- Edit Stuffed Belly ----
KeroItem g_stuffRow[kStuffN + 1] = {};
double g_stuffBeat = -10, g_stuffSaveAt = 0;
int g_stuffWho = -2;  // whose values the rows show
bool g_stuffDirty = false;
void loadStuffed() {
    auto kv = readIni(g_dir + "stuffed.ini");
    if (kv.count("hours")) g_stuffHours = std::max(1.f, std::min(24.f, strtof(kv["hours"].c_str(), nullptr)));
    for (int w = 0; w < 2; ++w) {
        g_stuff[w].clear();
        for (int i = 0; i < kStuffN; ++i) {
            auto it = kv.find(std::string(whoKey(w)) + "." + kStuffKeys[i]);
            const float v = it != kv.end() ? strtof(it->second.c_str(), nullptr) : kStuffShipped[w][i];
            g_stuff[w][kStuffKeys[i]] = std::isfinite(v) ? std::max(-100.f, std::min(200.f, v)) : kStuffShipped[w][i];
        }
    }
    g_stuffDirty = false, g_stuffWho = -2;
}
void saveStuffed() {
    std::ofstream f(g_dir + "stuffed.ini", std::ios::trunc);
    if (!f) return;
    f << "# Heavy Weight: the belly when it is full, on top of the body, percent. Written by Edit Stuffed Belly in the addon's menu.\r\n# hours: the game's, from full to empty.\r\nhours=" << g_stuffHours << "\r\n";
    for (int w = 0; w < 2; ++w) for (const char* k : kStuffKeys) f << whoKey(w) << "." << k << "=" << valOf(g_stuff[w], k) << "\r\n";
    g_stuffDirty = false;
}
void stuffChanged() { if (!g_stuffDirty) g_stuffDirty = true, g_stuffSaveAt = g_now + 5.0; }
void fillStuffed() {
    if (g_stuffWho < 0) return;
    g_filling = true;
    for (int i = 0; i < kStuffN; ++i) g_api->item_set_int(C(), g_stuffRow[i], int(std::lround(valOf(g_stuff[g_stuffWho], kStuffKeys[i]))));
    g_api->item_set_int(C(), g_stuffRow[kStuffN], int(std::lround(g_stuffHours)));
    g_filling = false;
}
void txtStuffed(void*, char* o, uint32_t n) {  // asked for while the page is in view: then the belly is shown full
    g_stuffBeat = g_now, g_stuffEdit = g_enabled && g_stuffOn ? g_pedWho : -1;
    if (g_stuffWho != g_pedWho) g_stuffWho = g_pedWho, fillStuffed();
    if (g_pedWho < 0) snprintf(o, n, "play as Jason or Lucia");
    else snprintf(o, n, g_stuffEdit < 0 ? "%s, not shown: switched off" : "%s, full", whoName(g_pedWho));
}
void txtFull(void*, char* o, uint32_t n) {
    if (g_pedWho < 0) snprintf(o, n, "-");
    else snprintf(o, n, "%.0f%%", g_st[g_pedWho].full * 100);
}
void onStuffSlide(void* u, int32_t v) {
    const int i = slotIn(u);
    if (g_filling || i < 0 || i > kStuffN) return;
    if (i == kStuffN) g_stuffHours = float(std::max(1, std::min(24, int(v))));
    else if (g_stuffWho >= 0) g_stuff[g_stuffWho][kStuffKeys[i]] = float(v);
    stuffChanged();
}
void onStuffDefault(void*) {
    if (g_stuffWho < 0) return;
    for (int i = 0; i < kStuffN; ++i) g_stuff[g_stuffWho][kStuffKeys[i]] = kStuffShipped[g_stuffWho][i];
    fillStuffed(), stuffChanged();
}
void onStuffFill(void* u) {
    const int w = menuWho();
    g_st[w].full = slotIn(u) ? std::min(1.f, g_st[w].full + 0.25f) : 0.f, g_dirty = true;
    notifyf("%s: the belly is %.0f%% full", whoName(w), g_st[w].full * 100);
}
void onStuffOn(void*, int on) { g_stuffOn = on != 0; }
void stuffPageTick() {
    if (g_stuffEdit >= 0 && (g_stuffEdit != g_pedWho || !g_stuffOn || g_now - g_stuffBeat > ((g_api->get_state(C()) & KEROSENE_STATE_MENU_OPEN) ? 1.0 : 0.3))) g_stuffEdit = -1;
    if (g_stuffDirty && (g_now >= g_stuffSaveAt || g_stuffSaveAt - g_now > 60)) saveStuffed();
}
void makeStuffedPage(void* c, KeroMenu page) {
    const KeroMenu m = g_api->menu_create(c, "Heavy Weight Stuffed Belly");
    g_api->add_link(c, page, "Edit Stuffed Belly", "How the belly looks when it is full, how long that lasts, and filling it by hand.", m);
    g_api->add_info(c, m, "Belly Shown", "While you are here, the character you play has a full belly. The sliders come on top of the body there is, so it fits every fat and muscle level.", txtStuffed, nullptr);
    static const struct { const char *name, *desc; int lo; } k[kStuffN] = {{"Belly Fat", "The whole belly bigger.", -100}, {"Belly Roundness", "Rounder and further out in the middle.", 0}, {"Love Handles", "The sides of the waist.", -100}};
    for (int i = 0; i < kStuffN; ++i) g_stuffRow[i] = g_api->add_int(c, m, k[i].name, k[i].desc, 0, k[i].lo, 200, 1, "%d%%", onStuffSlide, reinterpret_cast<void*>(intptr_t(i)));
    g_api->add_action(c, m, "Default Shape", "The three sliders back to how they came with the mod.", onStuffDefault, nullptr);
    g_stuffRow[kStuffN] = g_api->add_int(c, m, "Hours To Digest", "How many hours of the game's time it takes from full to empty. For both characters.", 8, 1, 24, 1, "%d h", onStuffSlide, reinterpret_cast<void*>(intptr_t(kStuffN)));
    g_api->add_info(c, m, "Full Now", "How full the belly of the character you play really is: seen once you leave this page.", txtFull, nullptr);
    g_api->add_action(c, m, "Fill Up +25%", "As after a meal, without eating. Calories stay as they are.", onStuffFill, reinterpret_cast<void*>(intptr_t(1)));
    g_api->add_action(c, m, "Empty", "Nothing in the belly any more.", onStuffFill, nullptr);
}
void onPreviewStage(void*, int32_t v) { g_previewStage = stageOrder(std::max(0, std::min(kAllStages - 1, v))), g_skinAt = 0; }
void onPreviewMuscle(void*, int32_t v) { g_previewMuscle = v != 0, g_skinAt = 0, ++cfit::g_version; }
void onPreviewMuscleAt(void*, int32_t v) { g_previewMuscleAt = std::max(0, std::min(kPreviewMuscles - 1, v)), g_skinAt = 0, ++cfit::g_version; }
void onSetMuscle(void* u) {
    if (slotIn(u) == 4 && menuWho() != LUCIA) return notifyf("Only Lucia has a fifth level");
    setGameLevels(menuWho(), slotIn(u), -1);
}
void onSetFat(void* u) { setGameLevels(menuWho(), -1, slotIn(u)); }
void txtGameLevels(void*, char* o, uint32_t n) {
    uint32_t f[6];
    const int w = menuWho();
    if (!recOk(w, f)) snprintf(o, n, "not found yet");
    else snprintf(o, n, "Muscle Level %u, Fat %s%s", std::min(4u, f[5]) + 1, kVanillaName[f[2]], skinPending(g_rec[w].S, false) == 1 ? " (body to follow)" : "");
}
void txtSkin(void*, char* o, uint32_t n) { snprintf(o, n, "%s", g_skinText.c_str()); }
void onReload(void*) {
    editEnd();
    loadShapes();
    loadStuffed();
    g_pagesWho = -2;
    cfit::g_fits.clear();
    cfit::loadFits();
    cfit::g_fitsDirty = false, ++cfit::g_version;
    notifyf("Heavy Weight: settings files reloaded");
}
void onEffectsOff(void*, const KeroEventV1*) {
    g_enabled = false;
    g_preview = g_previewMuscle = false;
}

// Everything of ours out of the game: no thread, hook or pointer of it leads here afterwards. Done once per run; how long
// it took.
bool g_running = false;
DWORD cleanUp() {
    if (!g_running) return 0;
    g_running = false;
    const DWORD t0 = GetTickCount();
    cfit::detach();
    liveStopFind();
    unhookSaves();
    dropCandidate();
    if (g_lentAt >= 0 && g_rec[LUCIA].object && !g_unlock) {
        uint32_t lock = 0;
        if (rd(g_rec[LUCIA].object + 76, lock)) recPut(g_rec[LUCIA].object + 76, lock | 1);
        g_lentAt = -1;
    }
    skinOff();
    calClose();
    unhookSetter();
    unhookAttrThunk();
    unhookMakeText();
    unhookRow();
    namesRestore();
    rewordOff();
    // the game's own body back (a reload would otherwise read our values as the game's); only on the game's script thread
    if (g_gameState > 0 && !g_fault && GetCurrentThreadId() == g_tickThread) {
        if (g_main.ped) restoreHold(g_main, storeOf(g_main.ped));
        for (auto& t : g_twins) restoreHold(t, storeOf(t.ped));
        for (auto& t : g_others) restoreHold(t, modelRecord(t.ped) == t.model ? storeOf(t.ped) : 0);
    }
    if (g_gameState > 0 && !g_fault && GetCurrentThreadId() == g_tickThread) face::tick(true);
    face::remove();
    if (g_dirty) saveState();
    if (cfit::g_fitsDirty) cfit::saveFits();
    saveNow();
    if (g_stuffDirty) saveStuffed();
    g_hookTried = g_attrTried = false;
    return GetTickCount() - t0;
}

}  // namespace

extern "C" {
KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_info(KeroseneAddonInfoV1* out) {
    out->abi_major = KEROSENE_ADDON_ABI_MAJOR;
    out->abi_minor = 1;
    snprintf(out->id, sizeof out->id, "%s", WS_ID);
    snprintf(out->name, sizeof out->name, "Heavy Weight");
    snprintf(out->version, sizeof out->version, "1.3.0");
    return KEROSENE_OK;
}

KEROSENE_EXPORT int32_t KEROSENE_CALL kerosene_addon_init(const KeroseneApiV1* api) {
    if (api->size < sizeof(KeroseneApiV1)) return KEROSENE_UNSUPPORTED_ABI;
    g_api = api;
    void* c = api->context;
    char dir[512] = "";
    if (api->get_data_dir(c, dir, sizeof dir) != KEROSENE_OK) return KEROSENE_ERROR;
    g_dir = dir;
    loadShapes();
    loadStuffed();
    loadKits();
    loadState();
    loadSlots();
    cfit::loadFits();

    const KeroMenu page = api->menu_create(c, "Heavy Weight");
    const KeroMenu tools = api->menu_create(c, "Heavy Weight Tools");
    api->add_info(c, page, "Character", "Whose body is shaped now.", txtWho, nullptr);
    api->add_info(c, page, "Fat", "The fat stage now (18 stages: Min, Low 1-4, Medium 1-3, Chubby 1-4, High 1-5, Max), then the game's own level and the stages added to it.",
                  txtStage, nullptr);
    api->add_info(c, page, "Muscles", "The muscle level now (Level 1 to 10, 11 for Lucia after a story mission), then the game's own level and the levels added to it.", txtMuscle, nullptr);
    api->add_info(c, page, "Save", "The save slot loaded: stages are kept per slot when the game saves.", txtSlot, nullptr);
    api->add_info(c, page, "Game Record", "The fitness script's own record of each character (found in the background): its fat level and the "
                  "change it will make tonight. At Max a day with a calorie surplus adds a stage, at Low one with a deficit takes one; the game stays where it is.", txtLive, nullptr);
    const KeroItem en = api->add_toggle(c, page, "Enabled", "Off: the game's own body.", 1, onEnabled, nullptr);
    const KeroItem nm = api->add_toggle(c, page, "Stage Names In Fitness App",
                                        "The Fitness app's Body Fat line and the pause menu's show the stage (e.g. Chubby 2) instead of the game's level.", 1, onNames, nullptr);
    const KeroItem cf = api->add_toggle(c, page, "Clothes Fit",
                                        "Clothes fitted per garment (Clothes page), shoulders and arms further out as the stage grows (how much: Edit Max Fat). From Chubby 1 on.", 1, onFit, nullptr);
    const KeroItem bp = api->add_toggle(c, page, "Belly Physics", "The belly swings as the body moves, and the clothes over it too: nothing at the game's own sizes, more with every stage (how much: Edit Max Fat). Needs Clothes Fit on.", 1, onBelly, nullptr);
    const KeroItem hp = api->add_toggle(c, page, "Arms Avoid Hips", "Each arm is pushed softly off its own hip, butt and thigh when they come too close. How close they may come: "
                                        "Edit Max Fat. Needs Clothes Fit on.", 1, onHips, nullptr);
    const KeroItem ul = api->add_toggle(c, page, "Unlock Weight Gain After Making Gainz", "After Making Gainz the story locks Lucia's weight for a while. On: sets muscle to Max instead of Enhanced, allowing gaining and losing fat. "
                                        "Off (closer to vanilla): muscle remains on Enhanced, weight can't be gained or lost (will stay at Low 4).", 1, onUnlock, nullptr);
    const KeroItem sb = api->add_toggle(c, page, "Stuffed Belly", "Eating makes the belly bigger for a while, more with every bite. It goes back as the game's time passes. How it looks: Edit Stuffed Belly.", 1, onStuffOn, nullptr);
    for (KeroItem i : {en, nm, cf, bp, hp, ul, sb}) api->item_set_saved(c, i, 1);
    makePages(c, page);
    makeStuffedPage(c, page);
    api->add_info(c, page, "Clothes Fit Now", "How far clothes are moved off the body now (the furthest point), and the shoulder width added.", txtFit, nullptr);
    const KeroMenu clothes = api->menu_create(c, "Heavy Weight Clothes");
    api->add_link(c, page, "Clothes Now Worn", "A size for each garment, remembered for it.", clothes);
    static const char* const kSlot[cfit::LAYERS] = {"Top, Dress or Skirt", "Bottoms", "Bra"};
    static const char* const kRows[cfit::LAYERS][5] = {{"Top", "Top Size", "Top Belly", "Belly Under Top", "Chest Under Top"},
                                                            {"Bottoms", "Bottoms Size", "Bottoms Belly", "Belly Under Bottoms", ""}, {"Bra", "Bra Size", "", "", "Chest Under Bra"}};
    for (int l = 0; l < cfit::LAYERS; ++l) {
        void* u = reinterpret_cast<void*>(intptr_t(l));
        SlotRows& s = g_rows[l];
        s.head = api->add_header(c, clothes, kSlot[l]);
        s.name = api->add_info(c, clothes, kRows[l][0], "The garment (its model's name), and what it shares its bones with: garments worn over each other get the "
                               "largest size any of them has.", txtGarment, u);
        if (l != cfit::BRA)
            s.under = api->add_float(c, clothes, kRows[l][3], "While this is worn, the belly's skin goes in by this much of what the stage added; the garment stays as it is. "
                                     "For clothes that cover the belly.", 0.f, 0.f, cfit::kUnderMost, 1.f, "-%.0f%%", onGarmentUnder, u);
        if (l != cfit::BOTTOM)
            s.chest = api->add_float(c, clothes, kRows[l][4], "The same for the breasts: their skin goes in while this is worn. Bras hang on it in part and go in a little too.",
                                     0.f, 0.f, cfit::kUnderMost, 1.f, "-%.0f%%", onGarmentChest, u);
        static const char* const kButt[] = {"Butt Under Top", "Butt Under Bottoms"};
        static const char* const kHips[] = {"Top Hips", "Bottoms Hips"};
        if (l != cfit::BRA) {
            s.butt = api->add_float(c, clothes, kButt[l], "The same for the butt: its skin goes in while this is worn.", 0.f, 0.f, cfit::kUnderMost, 1.f, "-%.0f%%",
                                    onGarmentButt, u);
            s.hips = api->add_float(c, clothes, kHips[l], "The garment itself smaller at the hips and butt: many dresses and pants puff out there at high stages.", 0.f, 0.f,
                                    cfit::kUnderMost, 1.f, "-%.0f%%", onGarmentHips, u);
            s.love = api->add_float(c, clothes, l == cfit::TOP ? "Love Handles With Top" : "Love Handles With Bottoms", "While this is worn, the stage's love handles "
                                    "(body.love_handles) are this much smaller, on her and on the garment.", 0.f, 0.f, 100.f, 5.f, "-%.0f%%", onGarmentLove, u);
        }
        if (l == cfit::TOP)
            s.arms = api->add_float(c, clothes, "Arms Under Top", "The same for the upper arms: their skin goes in below the sleeves while this is worn.", 0.f, 0.f,
                                    cfit::kUnderMost, 1.f, "-%.0f%%", onGarmentArms, u);
        s.size = api->add_float(c, clothes, kRows[l][1], "This garment's shape is this much larger than the body's, all over.", 0.f, 0.f, 10.f, 0.5f, "+%.1f%%",
                                onGarmentSize, u);
        if (l != cfit::BRA)
            s.belly = api->add_float(c, clothes, kRows[l][2], "More of it at the front of the waist only, on top of the size.", 0.f, 0.f, 15.f, 0.5f, "+%.1f%%",
                                     onGarmentBelly, u);
    }
    api->add_action(c, clothes, "Back to Defaults", "Forgets the sizes of what is worn now.", onGarmentReset, nullptr);
    api->add_link(c, page, "Tools", "Change the stage by hand, preview stages, reload settings files.", tools);

    api->add_action(c, tools, "Fat +1", "One fat level up now, from Min to Max. The game's own level is set along with it, so it goes into your next save.", onGain, nullptr);
    api->add_action(c, tools, "Fat -1", "One fat level down now, to Min. The game's own level is set along with it.", onLose, nullptr);
    api->add_action(c, tools, "Muscle +1", "One muscle level up now, to 10 (Lucia 11). The game's own level is set along with it, so it goes into your next save.", onMuscleGain, nullptr);
    api->add_action(c, tools, "Muscle -1", "One muscle level down now, to 1 (Lucia 5 in the story's muscle phase). The game's own level is set along with it.", onMuscleLose, nullptr);
    api->add_action(c, tools, "Back to the Game's Level", "Drops every added stage.", onResetExtra, nullptr);
    api->add_toggle(c, tools, "Preview Fat", "Show the fat stage below instead of the real one, with its skin detail (nothing is saved).", 0, onPreview, nullptr);
    static const char* names[kAllStages];
    for (int i = 0; i < kAllStages; ++i) names[i] = kStageName[stageOrder(i)];
    g_previewItem = api->add_list(c, tools, "Fat Stage", "The fat stage shown while Preview Fat is on.", names, kAllStages, stagePlace(0), onPreviewStage, nullptr);
    api->add_toggle(c, tools, "Preview Muscles", "Show the muscle level below on the body, with its skin detail (nothing is saved).", 0, onPreviewMuscle, nullptr);
    static const char* const kMuscleName[kPreviewMuscles] = {"Level 1", "Level 2", "Level 3", "Level 4", "Vanilla Level 5", "Vanilla Level 5, Steroids", "Level 5", "Level 6", "Level 7", "Level 8", "Level 9", "Level 10", "Level 11"};
    api->add_list(c, tools, "Muscle Level", "The muscle level shown while Preview Muscles is on: the game's own levels, then the added ones from Level 5 on. Vanilla Level 5 is for Lucia without fat, else Level 4 is shown.", kMuscleName, kPreviewMuscles, kPreviewMuscles - 1, onPreviewMuscleAt, nullptr);
    const KeroMenu gm = api->menu_create(c, "Game's Muscle Level"), gf = api->menu_create(c, "Game's Fat Level");
    api->add_link(c, tools, "Set Game's Muscle Level", "For testing: the game's own level, under the added stages. Changes the real level, so it goes into your next save.", gm);
    api->add_link(c, tools, "Set Game's Fat Level", "For testing: the game's own level, under the added stages. Changes the real level, so it goes into your next save.", gf);
    for (KeroMenu m : {gm, gf}) api->add_info(c, m, "Now", "The game's own levels of the character you play.", txtGameLevels, nullptr);
    static const char* const kMus[5] = {"Level 1 (Low)", "Level 2 (Medium)", "Level 3 (High)", "Level 4 (Max)", "Level 5 (Enhanced: Lucia, sets Fat to Low)"};
    for (int i = 0; i < 5; ++i) api->add_action(c, gm, kMus[i], "The body follows in a moment.", onSetMuscle, reinterpret_cast<void*>(intptr_t(i)));
    for (int i = 0; i < 4; ++i) api->add_action(c, gf, kVanillaName[i], i < 3 ? "The body follows in a moment. Drops the added fat stages. From muscle Level 5 it goes to Level 4." : "The body follows in a moment. The added stages go on from here.", onSetFat, reinterpret_cast<void*>(intptr_t(i)));
    api->add_info(c, tools, "Current Skin Texture", "The skin detail (normal map) worn now. At the game's own level 5 the story's choice decides. Which one our stages get: Edit Max Muscles > Skin Detail Texture.", txtSkin, nullptr);
    api->add_action(c, tools, "Reload Settings Files", "Reads garments.ini and the bodies (the folders presets and defaults) again, after a change by hand.", onReload, nullptr);

    api->subscribe(c, KEROSENE_EVENT_EFFECTS_OFF, onEffectsOff, nullptr);
    api->register_tick(c, tick, nullptr);
    g_running = true;
    const bool early = !g_patched.empty();
    if (hookSaves()) logf("save watch: %d import(s) of CreateFileW in the layer hooked%s", int(g_patched.size()), early ? " since the plugin was loaded" : "");
    else logf("save watch: CreateFileW import not found: stages are not kept per save");
    logf("Heavy Weight 1.3.0 started (data: %s)", dir);
    return KEROSENE_OK;
}

KEROSENE_EXPORT void KEROSENE_CALL kerosene_addon_shutdown(void) {
    const DWORD ms = cleanUp();
    logf("switched off in %lu ms", ms);
    g_api = nullptr;
}

// Insert: ViceHook frees the plugins without a word to Kerosene's addons (kerosene_addon_shutdown isn't called), so what
// we put into the game is taken out here. Kerosene may be gone already: nothing of its API is used.
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID exiting) {
    if (reason == DLL_PROCESS_ATTACH) {
        hookSaves();  // "Continue" reads its save before Kerosene starts the addon
    } else if (reason == DLL_PROCESS_DETACH && !exiting) {
        g_detaching = true;
        g_api = nullptr;
        cleanUp();
        unhookSaves();  // (cleanUp does nothing if the addon was never started)
    }
    return TRUE;
}
}
