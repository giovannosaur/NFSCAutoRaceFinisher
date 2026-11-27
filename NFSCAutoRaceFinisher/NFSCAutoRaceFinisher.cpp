// NFSCAutoRaceFinisher.asi  -  auto race finisher for Need for Speed Carbon (NFSC.exe v1.4)
//
// Two methods (ini [Main] Method, switchable in game with the Home key):
//
//  0 RAILS     The race AI steers the player car (Game_ForceAIControl) and the car is switched to the game's
//              emulated physics mode - the mode AIVehicle::UpdateSimplePhysics (0x427C70) uses for AI cars far
//              away from the player. The game turns simple physics off every frame for a car near the camera, so
//              we run our own copy of that algorithm: every frame the car is moved directly towards the AI
//              steering target, clamped into the road lanes and snapped to the ground, at a constant speed.
//              (Same technique as CarbonKart's Bullet Bill.)
//
//  1 TELEPORT  Race progress is counted by the race's Lua script: entering a checkpoint trigger ->
//              Game_NotifyCheckpointReached -> GRacerInfo::StartCheckpoint(cp), which only accepts the NEXT
//              checkpoint (ri+0x50 = checkpoints done this lap, ri+0x4C = laps done). The car is teleported to
//              the next checkpoint, swept through it (approach point, then on it) until the game's counter moves,
//              then on to the next one, then the finish line. ~2 frames per checkpoint.
//
// Hook: GManager::Update (vtable slot 0x9D8A44 -> 0x648000), the caller of GRaceStatus::Update, so other mods
// hooking the GRaceStatus::Update call (e.g. CarbonKart at 0x64802A) keep working in any load order.
//
// Flow per race:  OFF -> ARMED (race running, no NIS) -> WAIT_GO (AI forced, waiting for the green light: the car
// starts moving, or a timeout) -> DRIVE <-> RECOVER (rails stuck) -> DONE (finished).
// A NIS cutscene at any point drops control and goes back to ARMED.

#define ARF_VERSION "1.0"

// Logging (NFSCAutoRaceFinisher.log next to the .asi) exists only in Debug builds (or with ARF_LOGGING defined).
// Release builds contain no logging code at all.
#if defined(_DEBUG) || defined(ARF_LOGGING)
#define ARF_LOG 1
#else
#define ARF_LOG 0
#endif

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdarg>
#include <cstdlib>
#include <initializer_list>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif

// ------------------------------------------------------------------ game addresses (NFSC v1.4, verified)
namespace A {
    const uintptr_t VT_GMANAGER_UPDATE = 0x009D8A44;  // GManager vtable slot -> GManager::Update(float dt) 0x648000
    const uintptr_t FN_GMANAGER_UPDATE = 0x00648000;
    const uintptr_t FN_RS_UPDATE       = 0x00646B00;  // GRaceStatus::Update (only used for the version check)
    const uintptr_t RACESTATUS         = 0x00A98284;  // GRaceStatus::fObj
    const uintptr_t GAMESTATE          = 0x00A99BBC;  // 6 = in game
    const uintptr_t NIS_ACTIVE         = 0x00B4D964;  // != 0 while a NIS cutscene plays
    const uintptr_t FN_PARAMS_RACETYPE = 0x006136A0;
    const uintptr_t FN_PARAMS_ENSURE   = 0x0063C320;
    const uintptr_t FN_ATTR_NUMCP      = 0x0060E5F0;  // checkpoint count (ecx = [params+8], attrib 0x34AAE3FC)
    const uintptr_t FN_PARAMS_FINISHPOS= 0x0063CBA0;
    const uintptr_t FN_PARAMS_STARTPOS = 0x0063C690;
    const uintptr_t FN_PARAMS_NUMLAPS  = 0x0063F450;
    // Race progress is driven by the race's Lua script: a racer entering a checkpoint trigger -> script calls
    // Game_NotifyCheckpointReached(ISimable*, cp) 0x65B9E0 -> GRacerInfo::StartCheckpoint(cp) 0x644900:
    //     if (cp == ri[+0x50] + 1) ri[+0x50] = cp          (in order only)
    // Game_NotifyLapFinished 0x65E010 -> 0x647B80: ri[+0x4C] = laps done, ri[+0x50] = 0.
    // Checkpoint positions (params vtbl[0]) are the positions of the referenced gameplay objects (the triggers).
    const uintptr_t VT_GRACEPARAMS     = 0x009D8688;
    const uintptr_t VT_GRACECUSTOM     = 0x009D8694;
    const uintptr_t FN_RI_GETSIMABLE   = 0x00422730;  // GRacerInfo -> ISimable
    const uintptr_t FN_RI_GETPCT       = 0x00644730;  // GRacerInfo -> race % complete (float)
    const uintptr_t FN_PLAYERLIST_FIRST= 0x0042B490;
    const uintptr_t FN_FORCE_AI        = 0x0065C2C0;  // Game_ForceAIControl(int player)  (idempotent)
    const uintptr_t FN_CLEAR_AI        = 0x0065C330;  // Game_ClearAIControl(int player)
    const uintptr_t FN_ILIST_FIND      = 0x0060CB50;
    const uintptr_t IH_VEHICLEAI       = 0x004036A0;
    const uintptr_t IH_VEHICLE         = 0x00403D30;
    const uintptr_t FN_AI_SIMPLE_ON    = 0x0040A150, FN_AI_SIMPLE_IS = 0x0040A180, FN_AI_SIMPLE_OFF = 0x00418740;
    const uintptr_t FN_SET_PHYSMODE    = 0x006D6950;  // PVehicle::SetPhysicsMode (1 simulated, 2 emulated), mode at +0xA8
    const uintptr_t FN_WORLD_HEIGHT    = 0x00816DF0;  // WCollisionMgr::GetWorldHeightAtPointRigorous
    const uintptr_t WCOLL_LOADED       = 0x00B77EB8;
    const uintptr_t RB_GETLINVEL = 0x006C7000, RB_GETSPEED = 0x006C7020, RB_GETFWD = 0x006C70E0,
                    RB_SETLINVEL = 0x006E8230, RB_GETANGVEL = 0x006C7010, RB_SETANGVEL = 0x006E8250;
}
namespace O {
    const int RS_RACERS = 0x18, RS_RACER_STRIDE = 0x384, RS_COUNT = 0x6A08, RS_STATE = 0x6A14, RS_PARAMS = 0x6A1C;
    const int RI_RANK = 0x34, RI_FINISHED = 0x46, RI_LAPS = 0x4C, RI_CPS = 0x50;
    const int SIM_VT_GETPOS = 0x60, SIM_VT_GETRB = 0x54;
    // IRigidBody slots
    const int RB_GETPOS = 8, RB_GETLINVEL = 9, RB_GETANGVEL = 10, RB_GETSPEED = 11, RB_GETFWD = 13, RB_GETRIGHT = 14,
              RB_GETUP = 15, RB_SETPOS = 23, RB_SETLINVEL = 24, RB_SETANGVEL = 25, RB_SETORIENT = 28;
    const int VEH_PHYSMODE = 0xA8;
}
struct Vec3 { float x, y, z; };
typedef void  (__thiscall *GMUpdateFn)(void*, float);
typedef void* (__thiscall *PtrThisFn)(void*);
typedef int   (__thiscall *IntThisFn)(void*);
typedef float (__thiscall *FloatThisFn)(void*);
typedef void  (__thiscall *VecOutFn)(void*, Vec3*);
typedef void  (__thiscall *VecInFn)(void*, const Vec3*);
typedef void  (__thiscall *MtxInFn)(void*, const float*);
typedef void  (__thiscall *IntInFn)(void*, int);
typedef void* (__thiscall *IListFindFn)(void*, uintptr_t);
typedef void* (__cdecl    *FirstFn)(int);
typedef void  (__thiscall *CpVecFn)(void*, unsigned, Vec3*);
typedef unsigned (__thiscall *UintThisFn)(void*);
typedef void  (__thiscall *VoidThisFn)(void*);
struct WCollMgr { unsigned exclusion, primitives; };
typedef bool  (__thiscall *WorldHeightFn)(WCollMgr*, const Vec3*, float*, Vec3*);
template<class T> static T Rd(const void* p, int off) { return *(const T*)((const char*)p + off); }

// ------------------------------------------------------------------ config
struct Config {
    int   enabled       = 1;
    int   mode          = 0;       // 0 = hotkey only, 1 = on automatically in every race
    int   method        = 0;       // 0 = rails (drive fast along the route), 1 = teleport checkpoint to checkpoint
    int   toggleKey     = 'P';     // turns the autopilot on / off (only during a race)
    int   methodKey     = VK_HOME; // switches rails <-> teleport (only during a race, also live)
    float tpApproach    = 8.0f;    // teleport: first frame lands this far BEFORE the checkpoint (sweeps through it)
    float tpHoldSec     = 0.3f;    // wait at most this long for the game to confirm a checkpoint
    float tpSpeedKmh    = 250.0f;  // velocity given to the car while teleporting (along the checkpoint direction)
    int   tpFinishRetry = 3;       // finish line not confirmed: sweep through it again this many times
    float tpGiveUpSec   = 30.0f;   // teleporting longer than this without finishing -> give up
    int   tpFallback    = 1;       // 1 = after giving up, finish the race on the rails
    int   beep          = 1;
    char  disabledTypes[128] = "";
    int   forceAIEarly  = 1;       // let the AI hold the car during the countdown (it launches on GO by itself)
    float goSpeedKmh    = 5.0f;    // green light = the player car goes faster than this ...
    float goTimeoutSec  = 8.0f;    // ... or this long after the race became drivable (no NIS)
    float startDelaySec = 0.0f;    // extra wait after the green light before the rails start
    float speedKmh      = 450.0f;  // rail speed
    float rampSec       = 1.5f;    // time from the current speed up to SpeedKmh
    float endKmh        = 200.0f;  // speed handed back to normal physics (finish / stop / recover)
    float turnRate      = 12.0f;   // how fast the heading follows the AI target (1/s, higher = sharper)
    float cornerSlow    = 0.35f;   // 0..1 speed lost when the target is 90+ degrees off the nose
    int   laneClamp     = 1;       // keep the car between the road lane limits
    float targetMaxDist = 250.0f;  // AI target further than this is ignored (lane direction is used)
    float stuckSec      = 5.0f;    // no race progress for this long -> recover (0 = off)
    float recoverSec    = 2.0f;    // normal physics + AI driving for this long, then back on the rails
    int   stuckAction   = 1;       // 0 = recover with normal physics, 1 = teleport to the next checkpoint ahead
};
static Config cfg;
static char   g_dir[MAX_PATH];
#if ARF_LOG
static FILE*  g_log = nullptr;
static void Log(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
}
#else
#define Log(...) ((void)0)
#endif
static float IniF(const char* ini, const char* s, const char* k, float def) {
    char b[64], d[64]; snprintf(d, sizeof d, "%g", def);
    GetPrivateProfileStringA(s, k, d, b, sizeof b, ini); return (float)atof(b);
}
static int IniI(const char* ini, const char* s, const char* k, int def) {
    // accepts decimal or 0x.. hex
    char b[64], d[32]; snprintf(d, sizeof d, "%d", def);
    GetPrivateProfileStringA(s, k, d, b, sizeof b, ini); return (int)strtol(b, nullptr, 0);
}
static void LoadConfig() {
    char ini[MAX_PATH]; snprintf(ini, sizeof ini, "%s\\NFSCAutoRaceFinisher.ini", g_dir);
    cfg.enabled       = IniI(ini, "Main", "Enabled", cfg.enabled);
    cfg.mode          = IniI(ini, "Main", "Mode", cfg.mode);
    cfg.toggleKey     = IniI(ini, "Main", "ToggleKey", cfg.toggleKey);
    cfg.method        = IniI(ini, "Main", "Method", cfg.method);
    cfg.methodKey     = IniI(ini, "Main", "MethodKey", cfg.methodKey);
    cfg.tpApproach    = IniF(ini, "Teleport", "ApproachMeters", cfg.tpApproach);
    cfg.tpHoldSec     = IniF(ini, "Teleport", "ConfirmTimeoutSeconds", cfg.tpHoldSec);
    cfg.tpSpeedKmh    = IniF(ini, "Teleport", "SpeedKmh", cfg.tpSpeedKmh);
    cfg.tpFinishRetry = IniI(ini, "Teleport", "FinishRetries", cfg.tpFinishRetry);
    cfg.tpGiveUpSec   = IniF(ini, "Teleport", "GiveUpSeconds", cfg.tpGiveUpSec);
    cfg.tpFallback    = IniI(ini, "Teleport", "FallbackToRails", cfg.tpFallback);
    cfg.beep          = IniI(ini, "Main", "Beep", cfg.beep);
    GetPrivateProfileStringA("Main", "DisabledRaceTypes", "", cfg.disabledTypes, sizeof cfg.disabledTypes, ini);
    cfg.forceAIEarly  = IniI(ini, "Start", "AIDuringCountdown", cfg.forceAIEarly);
    cfg.goSpeedKmh    = IniF(ini, "Start", "GoSpeedKmh", cfg.goSpeedKmh);
    cfg.goTimeoutSec  = IniF(ini, "Start", "GoTimeoutSeconds", cfg.goTimeoutSec);
    cfg.startDelaySec = IniF(ini, "Start", "StartDelaySeconds", cfg.startDelaySec);
    cfg.speedKmh      = IniF(ini, "Drive", "SpeedKmh", cfg.speedKmh);
    cfg.rampSec       = IniF(ini, "Drive", "RampSeconds", cfg.rampSec);
    cfg.endKmh        = IniF(ini, "Drive", "EndSpeedKmh", cfg.endKmh);
    cfg.turnRate      = IniF(ini, "Drive", "TurnRate", cfg.turnRate);
    cfg.cornerSlow    = IniF(ini, "Drive", "CornerSlowdown", cfg.cornerSlow);
    cfg.laneClamp     = IniI(ini, "Drive", "LaneClamp", cfg.laneClamp);
    cfg.targetMaxDist = IniF(ini, "Drive", "TargetMaxDistance", cfg.targetMaxDist);
    cfg.stuckSec      = IniF(ini, "Safety", "StuckSeconds", cfg.stuckSec);
    cfg.recoverSec    = IniF(ini, "Safety", "RecoverSeconds", cfg.recoverSec);
    cfg.stuckAction   = IniI(ini, "Safety", "StuckAction", cfg.stuckAction);
    if (cfg.speedKmh < 10) cfg.speedKmh = 10;
    if (cfg.rampSec < 0) cfg.rampSec = 0;
    if (cfg.turnRate < 0.5f) cfg.turnRate = 0.5f;
    if (cfg.cornerSlow < 0) cfg.cornerSlow = 0; if (cfg.cornerSlow > 0.95f) cfg.cornerSlow = 0.95f;
    if (cfg.recoverSec < 0.2f) cfg.recoverSec = 0.2f;
    if (cfg.method != 1) cfg.method = 0;
    if (cfg.tpApproach < 0) cfg.tpApproach = 0;
    if (cfg.tpHoldSec < 0.02f) cfg.tpHoldSec = 0.02f;
    if (cfg.tpFinishRetry < 0) cfg.tpFinishRetry = 0;
}
static bool RaceTypeDisabled(int type) {
    char buf[128]; strncpy(buf, cfg.disabledTypes, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (char* t = strtok(buf, ", "); t; t = strtok(nullptr, ", ")) if (atoi(t) == type) return true;
    return false;
}

// ------------------------------------------------------------------ math
static Vec3  Cross(const Vec3& a, const Vec3& b) { return Vec3{ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec3  Norm(const Vec3& a) { float l = sqrtf(Dot(a, a)); return l > 1e-6f ? Vec3{ a.x / l, a.y / l, a.z / l } : Vec3{ 0, 0, 0 }; }

// ------------------------------------------------------------------ game helpers
static void* RacerInfo(void* rs, int i) { return (char*)rs + O::RS_RACERS + i * O::RS_RACER_STRIDE; }
static void* RacerSimable(void* ri) { return ((PtrThisFn)A::FN_RI_GETSIMABLE)(ri); }
static void* SimableRB(void* sim) { return sim ? ((PtrThisFn)(*(void***)sim)[O::SIM_VT_GETRB / 4])(sim) : nullptr; }
static bool RBOk(void* rb) {
    if (!rb) return false;
    void** vt = *(void***)rb;
    return (uintptr_t)vt[O::RB_GETLINVEL] == A::RB_GETLINVEL && (uintptr_t)vt[O::RB_GETSPEED] == A::RB_GETSPEED &&
           (uintptr_t)vt[O::RB_GETFWD] == A::RB_GETFWD && (uintptr_t)vt[O::RB_SETLINVEL] == A::RB_SETLINVEL &&
           (uintptr_t)vt[O::RB_GETANGVEL] == A::RB_GETANGVEL && (uintptr_t)vt[O::RB_SETANGVEL] == A::RB_SETANGVEL;
}
static void* PlayerSimable() {
    void* pl = ((FirstFn)A::FN_PLAYERLIST_FIRST)(1);
    return pl ? ((PtrThisFn)(*(void***)pl)[1])(pl) : nullptr;
}
static float SpeedKmh(void* sim) {
    void* rb = SimableRB(sim);
    return RBOk(rb) ? ((FloatThisFn)(*(void***)rb)[O::RB_GETSPEED])(rb) * 3.6f : 0.0f;
}
static bool GameHasFocus() {
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
static void* VehicleAI(void* sim) {
    void* il = sim ? Rd<void*>(sim, 4) : nullptr;
    if (!il) return nullptr;
    void* ai = ((IListFindFn)A::FN_ILIST_FIND)(il, A::IH_VEHICLEAI);
    if (!ai) return nullptr;
    void** vt = *(void***)ai;
    if ((uintptr_t)vt[0xA4 / 4] != A::FN_AI_SIMPLE_ON || (uintptr_t)vt[0xA8 / 4] != A::FN_AI_SIMPLE_IS ||
        (uintptr_t)vt[0xAC / 4] != A::FN_AI_SIMPLE_OFF) return nullptr;
    return ai;
}
// IVehicle::SetPhysicsMode, found in the IVehicle vtable; only called when the mode really changes
static bool SetPhysicsMode(void* sim, int mode) {
    void* il = sim ? Rd<void*>(sim, 4) : nullptr;
    if (!il) return false;
    void* veh = ((IListFindFn)A::FN_ILIST_FIND)(il, A::IH_VEHICLE);
    if (!veh) return false;
    void** vt = *(void***)veh;
    for (int k = 0; k < 96; ++k)
        if ((uintptr_t)vt[k] == A::FN_SET_PHYSMODE) {
            if (Rd<int>(veh, O::VEH_PHYSMODE) != mode) ((IntInFn)vt[k])(veh, mode);
            return true;
        }
    return false;
}
static void SetSpeedAlongNose(void* sim, float kmh, bool onlyIfSlower) {
    void* rb = SimableRB(sim);
    if (!RBOk(rb)) return;
    void** vt = *(void***)rb;
    Vec3 v = *(const Vec3*)((PtrThisFn)vt[O::RB_GETLINVEL])(rb);
    Vec3 f{}; ((VecOutFn)vt[O::RB_GETFWD])(rb, &f);
    float fl = sqrtf(f.x * f.x + f.z * f.z); if (fl < 1e-3f) return;
    float sp = kmh / 3.6f, cur = sqrtf(v.x * v.x + v.z * v.z);
    if (onlyIfSlower && cur >= sp) return;
    v.x = f.x / fl * sp; v.z = f.z / fl * sp;
    ((VecInFn)vt[O::RB_SETLINVEL])(rb, &v);
}
static bool GroundHeight(float x, float yHint, float z, float* h, Vec3* normal) {
    if (!*(void**)A::WCOLL_LOADED) return false;
    WCollMgr m{ 0, 3 };
    Vec3 p{ x, yHint, z }, n{ 0, 1, 0 };
    bool ok = ((WorldHeightFn)A::FN_WORLD_HEIGHT)(&m, &p, h, &n);
    if (ok && normal) *normal = n;
    return ok;
}

// race parameters: checkpoints / finish / laps
static void ParamsEnsure(void* params) {
    for (int off : { 0x0C, 0x10 }) {
        void* sub = Rd<void*>(params, off);
        if (sub && *(int*)sub == 0) ((VoidThisFn)A::FN_PARAMS_ENSURE)(sub);
    }
}
static bool ParamsOk(void* params) {
    uintptr_t vt = params ? Rd<uintptr_t>(params, 0) : 0;
    return vt == A::VT_GRACEPARAMS || vt == A::VT_GRACECUSTOM;
}
static unsigned NumCheckpoints(void* params) {
    ParamsEnsure(params);
    void* inst = Rd<void*>(params, 0x08);
    return inst ? ((UintThisFn)A::FN_ATTR_NUMCP)(inst) : 0;
}
static void CheckpointPos(void* params, unsigned i, Vec3* out) { ((CpVecFn)(*(void***)params)[0])(params, i, out); }
static void CheckpointDir(void* params, unsigned i, Vec3* out) { ((CpVecFn)(*(void***)params)[1])(params, i, out); }

// ------------------------------------------------------------------ state
enum State { ST_OFF, ST_ARMED, ST_WAIT_GO, ST_DRIVE, ST_RECOVER, ST_DONE };
[[maybe_unused]] static const char* kStateName[] = { "OFF", "ARMED", "WAIT_GO", "DRIVE", "RECOVER", "DONE" };
static GMUpdateFn g_origUpdate = nullptr;
static bool  g_on = false;          // the user wants the autopilot (current / next race)
static bool  g_keyPrev = false;
static bool  g_inRace = false;
static void* g_params = nullptr;
static int   g_raceType = -1;
static bool  g_typeOff = false;
static State g_st = ST_OFF;
static float g_t = 0;               // time in the current state
static bool  g_goSeen = false;
static float g_goT = 0;
static bool  g_aiForced = false;
static bool  g_rails = false;
static float g_rideOff = 0.6f, g_handed = 1.0f, g_curSpeed = 0;
static float g_bestPct = -1, g_stuckT = 0;
static int   g_playerIdx = -1;
static int   g_railLogs = 0, g_failLogs = 0;
static float g_lastY = 0;
static int   g_methodNow = 0;       // method driving right now
static int   g_wantMethod = 0;      // method asked for (ini / Home key); rails after a teleport give-up

static void SetState(State s, const char* why) {
    if (s == g_st) return;
    Log("state %s -> %s (%s)", kStateName[g_st], kStateName[s], why);
    g_st = s; g_t = 0;
}
static void SetPlayerAI(bool on) {
    if (on) { ((void (__cdecl*)(int))A::FN_FORCE_AI)(0); if (!g_aiForced) Log("player car: AI control ON"); g_aiForced = true; }
    else if (g_aiForced) { ((void (__cdecl*)(int))A::FN_CLEAR_AI)(0); g_aiForced = false; Log("player car: AI control OFF"); }
}
static void Feedback(bool on) {
    if (cfg.beep) MessageBeep(on ? MB_ICONASTERISK : MB_ICONHAND);
}

// ------------------------------------------------------------------ rails (CarbonKart BulletBegin / BulletSustain)
static bool RailsBegin(void* sim, bool needAI = true) {
    void* rb = SimableRB(sim);
    void* ai = needAI ? VehicleAI(sim) : (void*)1;
    if (!RBOk(rb) || !ai) {
        if (g_failLogs < 5) { ++g_failLogs; Log("rails not ready yet (rigid body %s, vehicle AI %s)", RBOk(rb) ? "ok" : "missing", ai ? "ok" : "missing"); }
        return false;
    }
    if (!SetPhysicsMode(sim, 2)) { if (g_failLogs < 5) { ++g_failLogs; Log("rails: SetPhysicsMode not found"); } return false; }
    void** vt = *(void***)rb;
    Vec3 p = *(const Vec3*)((PtrThisFn)vt[O::RB_GETPOS])(rb);
    float g;
    g_rideOff = GroundHeight(p.x, p.y + 1.5f, p.z, &g, nullptr) ? p.y - g : 0.6f;
    if (g_rideOff < 0.2f) g_rideOff = 0.2f;
    if (g_rideOff > 1.5f) g_rideOff = 1.5f;
    Vec3 rgt{}, up{}, fwd{};
    ((VecOutFn)vt[O::RB_GETRIGHT])(rb, &rgt); ((VecOutFn)vt[O::RB_GETUP])(rb, &up); ((VecOutFn)vt[O::RB_GETFWD])(rb, &fwd);
    g_handed = Dot(Cross(up, fwd), rgt) >= 0 ? 1.0f : -1.0f;
    g_curSpeed = ((FloatThisFn)vt[O::RB_GETSPEED])(rb);
    g_lastY = p.y;
    g_rails = true; g_railLogs = 0;
    if (needAI) Log("rails ON at %.0f km/h -> %.0f km/h (ride height %.2f m)", g_curSpeed * 3.6f, cfg.speedKmh, g_rideOff);
    else Log("emulated physics ON for teleporting (ride height %.2f m)", g_rideOff);
    return true;
}
static void RailsEnd(void* sim, const char* why) {
    if (!g_rails) return;
    g_rails = false;
    if (sim) {
        SetPhysicsMode(sim, 1);
        float kmh = g_curSpeed * 3.6f; if (kmh > cfg.endKmh) kmh = cfg.endKmh;
        SetSpeedAlongNose(sim, kmh, false);
    }
    Log("%s OFF (%s)", g_methodNow == 1 ? "teleport" : "rails", why);
}
static void RailsStep(void* sim, float dt) {
    void* rb = SimableRB(sim);
    void* ai = VehicleAI(sim);
    if (!RBOk(rb) || !ai) return;
    SetPhysicsMode(sim, 2);   // something (another mod, the game) may have switched it back
    void** vt = *(void***)rb;
    Vec3 p = *(const Vec3*)((PtrThisFn)vt[O::RB_GETPOS])(rb);
    Vec3 f0{}; ((VecOutFn)vt[O::RB_GETFWD])(rb, &f0);
    float cl = sqrtf(f0.x * f0.x + f0.z * f0.z);
    Vec3 cur = cl > 1e-3f ? Vec3{ f0.x / cl, 0, f0.z / cl } : Vec3{ 0, 0, 1 };

    // direction: AI steering target [AIVehicle+0x98] = [IVehicleAI+0x54]; fallback lane direction, then the nose
    Vec3 T = Rd<Vec3>(ai, 0x54);
    char* lane = Rd<char*>(ai, 0x38);
    bool laneOk = lane && Rd<unsigned char>(lane, 0x5D);
    float tx = T.x - p.x, tz = T.z - p.z, td = sqrtf(tx * tx + tz * tz);
    Vec3 dir; [[maybe_unused]] const char* src;
    if (td > 1.0f && td < cfg.targetMaxDist) { dir = Vec3{ tx / td, 0, tz / td }; src = "AI target"; }
    else if (laneOk) {
        float lx = Rd<float>(lane, 0x20), lz = Rd<float>(lane, 0x24), ll = sqrtf(lx * lx + lz * lz);
        dir = ll > 1e-3f ? Vec3{ lx / ll, 0, lz / ll } : cur;
        if (Dot(dir, cur) < 0) { dir.x = -dir.x; dir.z = -dir.z; }
        src = "lane";
    } else { dir = cur; src = "nose"; }

    // speed: ramp up, slower when the target is far off the nose
    float cosA = Dot(dir, cur); if (cosA > 1) cosA = 1; if (cosA < -1) cosA = -1;
    float off = 1.0f - cosA; if (off > 1) off = 1;
    float target = cfg.speedKmh / 3.6f * (1.0f - cfg.cornerSlow * off);
    float accel = cfg.rampSec > 0.01f ? (cfg.speedKmh / 3.6f) / cfg.rampSec : 1e6f;
    if (g_curSpeed < target) { g_curSpeed += accel * dt; if (g_curSpeed > target) g_curSpeed = target; }
    else { g_curSpeed -= 2.0f * accel * dt; if (g_curSpeed < target) g_curSpeed = target; }
    if (g_curSpeed < 1.0f) g_curSpeed = 1.0f;
    float sp = g_curSpeed;

    // turn fast but smooth
    float k = 1.0f - expf(-cfg.turnRate * dt);
    Vec3 nd{ cur.x + (dir.x - cur.x) * k, 0, cur.z + (dir.z - cur.z) * k };
    float nl = sqrtf(nd.x * nd.x + nd.z * nd.z);
    if (nl > 1e-3f) dir = Vec3{ nd.x / nl, 0, nd.z / nl };

    Vec3 np{ p.x + dir.x * sp * dt, p.y, p.z + dir.z * sp * dt };
    // inside the road lanes (lane +0x40 pos, +0x20/+0x24 dir, +0x30/+0x34 limits), like UpdateSimplePhysics
    if (cfg.laneClamp && laneOk) {
        float lx = Rd<float>(lane, 0x40), lz = Rd<float>(lane, 0x48), d20 = Rd<float>(lane, 0x20), d24 = Rd<float>(lane, 0x24);
        float lat = (np.x - lx) * d24 - (np.z - lz) * d20, lo = Rd<float>(lane, 0x30), hi = Rd<float>(lane, 0x34), corr = 0;
        if (lat < lo) corr = lo - lat; else if (lat > hi) corr = hi - lat;
        if (corr != 0 && lo < hi) { np.x += corr * d24; np.z -= corr * d20; }
    }
    // ground + orientation from the road surface
    float g; Vec3 n{ 0, 1, 0 };
    if (GroundHeight(np.x, p.y + 2.0f, np.z, &g, &n)) np.y = g + g_rideOff;
    n = Norm(n); if (n.y < 0.3f) n = Vec3{ 0, 1, 0 };
    Vec3 fwd = Norm(Vec3{ dir.x - n.x * Dot(dir, n), dir.y - n.y * Dot(dir, n), dir.z - n.z * Dot(dir, n) });
    Vec3 rgt = Cross(n, fwd); rgt = Vec3{ rgt.x * g_handed, rgt.y * g_handed, rgt.z * g_handed };
    float M[16] = { rgt.x, rgt.y, rgt.z, 0,  n.x, n.y, n.z, 0,  fwd.x, fwd.y, fwd.z, 0,  0, 0, 0, 1 };
    ((MtxInFn)vt[O::RB_SETORIENT])(rb, M);
    ((VecInFn)vt[O::RB_SETPOS])(rb, &np);
    Vec3 v{ fwd.x * sp, fwd.y * sp, fwd.z * sp }, w0{ 0, 0, 0 };
    ((VecInFn)vt[O::RB_SETLINVEL])(rb, &v);
    ((VecInFn)vt[O::RB_SETANGVEL])(rb, &w0);
    g_lastY = np.y;
    if (g_railLogs < 3) { ++g_railLogs; Log("  rails step: dir from %s, target %.1f m, lane %s, %.0f km/h", src, td, laneOk ? "ok" : "none", sp * 3.6f); }
}

// ------------------------------------------------------------------ teleport (checkpoint to checkpoint)
// Closed loop on the game's own counters: target = checkpoint after the last one the race script accepted
// (ri+0x50, reset on every lap ri+0x4C), or the finish line once they are all done. Each target is swept through
// (frame 0: ApproachMeters before it, frame 1: on it, then creeping forward) until the counter moves, so the
// trigger sees the car both "crossing" and "inside". Not confirmed in time: a checkpoint is skipped (some race types
// may not report checkpoints), the finish line is swept again.
struct Tp {
    void* params = nullptr; unsigned n = 0; int laps = 1; Vec3 start{}, finish{};
    int idx = 0, lastLaps = 0, lastCps = 0, frame = 0, retries = 0, confirmed = 0, skipped = 0;
    float holdT = 0, totalT = 0;
};
static Tp  g_tp;

static void Place(void* sim, const Vec3& pos, const Vec3& dir, float speed) {
    void* rb = SimableRB(sim);
    if (!RBOk(rb)) return;
    SetPhysicsMode(sim, 2);
    void** vt = *(void***)rb;
    Vec3 np = pos; float g; Vec3 n{ 0, 1, 0 };
    np.y = GroundHeight(pos.x, pos.y + 3.0f, pos.z, &g, &n) ? g + g_rideOff : pos.y + g_rideOff;
    n = Norm(n); if (n.y < 0.3f) n = Vec3{ 0, 1, 0 };
    Vec3 fwd = Norm(Vec3{ dir.x - n.x * Dot(dir, n), dir.y - n.y * Dot(dir, n), dir.z - n.z * Dot(dir, n) });
    Vec3 rgt = Cross(n, fwd); rgt = Vec3{ rgt.x * g_handed, rgt.y * g_handed, rgt.z * g_handed };
    float M[16] = { rgt.x, rgt.y, rgt.z, 0,  n.x, n.y, n.z, 0,  fwd.x, fwd.y, fwd.z, 0,  0, 0, 0, 1 };
    ((MtxInFn)vt[O::RB_SETORIENT])(rb, M);
    ((VecInFn)vt[O::RB_SETPOS])(rb, &np);
    Vec3 v{ fwd.x * speed, fwd.y * speed, fwd.z * speed }, w0{ 0, 0, 0 };
    ((VecInFn)vt[O::RB_SETLINVEL])(rb, &v);
    ((VecInFn)vt[O::RB_SETANGVEL])(rb, &w0);
}
static Vec3 Flat(const Vec3& a, const Vec3& fallback) {
    float l = sqrtf(a.x * a.x + a.z * a.z);
    return l > 1e-3f ? Vec3{ a.x / l, 0, a.z / l } : fallback;
}
static bool TpTarget(int idx, Vec3* pos, Vec3* dir) {
    Tp& T = g_tp;
    if (idx < (int)T.n) {
        CheckpointPos(T.params, (unsigned)idx, pos);
        Vec3 d{}; CheckpointDir(T.params, (unsigned)idx, &d);
        Vec3 prev = T.start; if (idx > 0) CheckpointPos(T.params, (unsigned)idx - 1, &prev);
        *dir = Flat(d, Flat(Vec3{ pos->x - prev.x, 0, pos->z - prev.z }, Vec3{ 0, 0, 1 }));
        return true;
    }
    *pos = T.finish;
    Vec3 prev = T.start; if (T.n > 0) CheckpointPos(T.params, T.n - 1, &prev);
    *dir = Flat(Vec3{ pos->x - prev.x, 0, pos->z - prev.z }, Vec3{ 0, 0, 1 });
    return true;
}
static bool TeleportBegin(void* rs, void* ri, void* sim) {
    void* params = Rd<void*>(rs, O::RS_PARAMS);
    if (!ParamsOk(params)) { Log("teleport: unexpected race parameters"); return false; }
    if (!RailsBegin(sim, false)) return false;
    Tp& T = g_tp; T = Tp();
    T.params = params;
    T.n = NumCheckpoints(params); if (T.n > 64) T.n = 64;
    T.laps = ((IntThisFn)A::FN_PARAMS_NUMLAPS)(params);
    ((VecOutFn)A::FN_PARAMS_STARTPOS)(params, &T.start);
    ((VecOutFn)A::FN_PARAMS_FINISHPOS)(params, &T.finish);
    T.lastLaps = Rd<int>(ri, O::RI_LAPS); T.lastCps = Rd<int>(ri, O::RI_CPS);
    T.idx = T.lastCps < 0 ? 0 : (T.lastCps > (int)T.n ? (int)T.n : T.lastCps);
    g_curSpeed = cfg.tpSpeedKmh / 3.6f;
    Log("teleport ON: %u checkpoints, %d laps, start (%.1f, %.1f, %.1f) finish (%.1f, %.1f, %.1f), game counters lap %d cp %d",
        T.n, T.laps, T.start.x, T.start.y, T.start.z, T.finish.x, T.finish.y, T.finish.z, T.lastLaps, T.lastCps);
    for (unsigned i = 0; i < T.n; ++i) { Vec3 p, d; TpTarget((int)i, &p, &d); Log("  cp[%2u] (%.1f, %.1f, %.1f) dir (%.2f, %.2f)", i, p.x, p.y, p.z, d.x, d.z); }
    return true;
}
// false = give up
static bool TeleportStep(void* ri, void* sim, float dt) {
    Tp& T = g_tp;
    T.totalT += dt;
    int laps = Rd<int>(ri, O::RI_LAPS), cps = Rd<int>(ri, O::RI_CPS);
    if (laps != T.lastLaps) {
        Log("  lap %d -> %d confirmed (t=%.2f s)", T.lastLaps, laps, T.totalT);
        T.lastLaps = laps; T.lastCps = cps; T.idx = 0; T.frame = 0; T.holdT = 0; T.retries = 0; ++T.confirmed;
    } else if (cps != T.lastCps) {
        // a change seen while we stand on the target belongs to it; during the approach frame it is a late one
        [[maybe_unused]] int before = T.idx;
        T.idx = T.frame >= 1 ? (T.idx + 1 > cps ? T.idx + 1 : cps) : (T.idx > cps ? T.idx : cps);
        if (T.idx > (int)T.n) T.idx = (int)T.n;
        Log("  checkpoint %d -> %d confirmed by the game (target %d -> %d, t=%.2f s)", T.lastCps, cps, before, T.idx, T.totalT);
        T.lastCps = cps; T.frame = 0; T.holdT = 0; ++T.confirmed;
    }
    Vec3 pos, dir; TpTarget(T.idx, &pos, &dir);
    float sp = cfg.tpSpeedKmh / 3.6f;
    int f = T.frame++;
    float along = f == 0 ? -cfg.tpApproach : (f == 1 ? 0.0f : ((f - 1) * 1.0f > 4.0f ? 4.0f : (f - 1) * 1.0f));
    Place(sim, Vec3{ pos.x + dir.x * along, pos.y, pos.z + dir.z * along }, dir, sp);
    if (f >= 1 && (T.holdT += dt) >= cfg.tpHoldSec) {
        if (T.idx < (int)T.n) {
            Log("  checkpoint target %d not confirmed after %.2f s -> next", T.idx, T.holdT);
            ++T.idx; ++T.skipped;
        } else if (++T.retries > cfg.tpFinishRetry) {
            Log("  finish line not confirmed after %d sweeps -> give up", T.retries);
            return false;
        } else Log("  finish line not confirmed, sweep %d", T.retries + 1);
        T.frame = 0; T.holdT = 0;
    }
    if (T.totalT > cfg.tpGiveUpSec) { Log("  teleporting for %.1f s without finishing -> give up", T.totalT); return false; }
    return true;
}

// rails got stuck: put the car on the next checkpoint that is still AHEAD of it (along that checkpoint's direction),
// starting from the game's own counter. false = nothing suitable (then the normal-physics recover is used)
static bool UnstickTeleport(void* rs, void* ri, void* sim) {
    void* params = Rd<void*>(rs, O::RS_PARAMS);
    if (!ParamsOk(params)) return false;
    Tp& T = g_tp; T = Tp(); T.params = params;
    T.n = NumCheckpoints(params); if (T.n > 64) T.n = 64;
    ((VecOutFn)A::FN_PARAMS_STARTPOS)(params, &T.start);
    ((VecOutFn)A::FN_PARAMS_FINISHPOS)(params, &T.finish);
    void* rb = SimableRB(sim);
    if (!RBOk(rb)) return false;
    Vec3 car = *(const Vec3*)((PtrThisFn)(*(void***)rb)[O::RB_GETPOS])(rb);
    int cps = Rd<int>(ri, O::RI_CPS); if (cps < 0) cps = 0;
    for (int k = cps; k <= (int)T.n && k <= cps + 2; ++k) {
        Vec3 pos, dir; TpTarget(k, &pos, &dir);
        float ahead = (pos.x - car.x) * dir.x + (pos.z - car.z) * dir.z;
        if (ahead < 5.0f) continue;                       // already at / past this one
        Place(sim, Vec3{ pos.x - dir.x * cfg.tpApproach, pos.y, pos.z - dir.z * cfg.tpApproach }, dir, g_curSpeed);
        Log("unstick: teleported to %s %d (%.0f m ahead, game counter cp %d)", k < (int)T.n ? "checkpoint" : "finish", k, ahead, cps);
        return true;
    }
    Log("unstick: no checkpoint ahead found (counter cp %d of %u)", cps, T.n);
    return false;
}

// ------------------------------------------------------------------ per-frame logic
static void ResetRace() {
    g_inRace = false; g_params = nullptr; g_raceType = -1; g_typeOff = false;
    g_st = ST_OFF; g_t = 0; g_goSeen = false; g_goT = 0; g_rails = false; g_aiForced = false;
    g_bestPct = -1; g_stuckT = 0; g_playerIdx = -1; g_failLogs = 0;
    g_on = cfg.mode == 1;
    g_methodNow = g_wantMethod = cfg.method;
}
static const char* MethodName(int m) { return m == 1 ? "TELEPORT" : "RAILS"; }
// start driving with the current method (true = engaged)
static bool Engage(void* rs, void* ri, void* sim) {
    if (g_methodNow == 1) return TeleportBegin(rs, ri, sim);
    SetPlayerAI(true);
    if (!RailsBegin(sim)) return false;
    g_bestPct = -1; g_stuckT = 0;
    return true;
}
// the race was left / restarted while we were driving: give the car back
static void LeaveRace(void* rs) {
    if (g_playerIdx >= 0 && (g_rails || g_aiForced)) {
        void* ri = RacerInfo(rs, g_playerIdx);
        if (g_rails) RailsEnd(RacerSimable(ri), "race left");
        if (!Rd<unsigned char>(ri, O::RI_FINISHED)) SetPlayerAI(false);
    }
    Log("==== race ended / left");
    ResetRace();
}
static void Release(void* sim, bool clearAI, const char* why) {
    RailsEnd(sim, why);
    if (clearAI) SetPlayerAI(false);
}
static void Tick(float dt) {
    void* rs = *(void**)A::RACESTATUS;
    if (!rs) { if (g_inRace) ResetRace(); return; }
    int raceState = Rd<int>(rs, O::RS_STATE);
    void* params = Rd<void*>(rs, O::RS_PARAMS);
    if (raceState != 1 || !params) { if (g_inRace) LeaveRace(rs); return; }
    if (!g_inRace || params != g_params) {
        if (g_inRace) LeaveRace(rs);
        ResetRace();
        g_inRace = true; g_params = params;
        uintptr_t pvt = Rd<uintptr_t>(params, 0);
        g_raceType = (pvt == A::VT_GRACEPARAMS || pvt == A::VT_GRACECUSTOM) ? ((IntThisFn)A::FN_PARAMS_RACETYPE)(params) : -1;
        g_typeOff = RaceTypeDisabled(g_raceType);
        Log("==== RACE START  type=%d%s  racers=%d  autopilot=%s", g_raceType, g_typeOff ? " (disabled in ini)" : "",
            Rd<int>(rs, O::RS_COUNT), g_on ? "ON" : "off");
    }
    // hotkeys: only during a race
    bool down = cfg.toggleKey && GameHasFocus() && (GetAsyncKeyState(cfg.toggleKey) & 0x8000);
    bool pressed = down && !g_keyPrev; g_keyPrev = down;
    if (pressed) { g_on = !g_on; Feedback(g_on); Log("hotkey: autopilot %s", g_on ? "ON" : "OFF"); }
    bool mdown = cfg.methodKey && GameHasFocus() && (GetAsyncKeyState(cfg.methodKey) & 0x8000);
    static bool s_mPrev = false;
    if (mdown && !s_mPrev) {
        cfg.method = 1 - cfg.method;
        if (cfg.beep) MessageBeep(cfg.method == 1 ? MB_ICONEXCLAMATION : MB_OK);
        Log("hotkey: method -> %s", MethodName(cfg.method));
        g_wantMethod = cfg.method;
        if (g_st != ST_DRIVE) g_methodNow = cfg.method;   // while driving: switched in the DRIVE state
    }
    s_mPrev = mdown;

    if (dt <= 0) return;           // paused / frozen frame: never move the car
    if (dt > 0.1f) dt = 0.1f;
    g_t += dt;

    // find the player's racer slot
    void* ps = PlayerSimable();
    int count = Rd<int>(rs, O::RS_COUNT); if (count > 32) count = 32;
    int idx = -1;
    if (ps) for (int i = 0; i < count; ++i) if (RacerSimable(RacerInfo(rs, i)) == ps) { idx = i; break; }
    if (idx < 0) return;
    g_playerIdx = idx;
    void* ri = RacerInfo(rs, idx);
    void* sim = ps;
    bool finished = Rd<unsigned char>(ri, O::RI_FINISHED) != 0;

    if (finished) {
        if (g_st != ST_DONE && g_st != ST_OFF) {
            RailsEnd(sim, "finished");
            g_aiForced = false;    // the game drives the car after the finish line itself
            Log("player finished, rank %d", Rd<int>(ri, O::RI_RANK));
            if (g_methodNow == 1) Log("teleport: %.2f s, %d confirmations, %d unconfirmed checkpoints skipped", g_tp.totalT, g_tp.confirmed, g_tp.skipped);
        }
        g_st = ST_DONE;
        return;
    }
    if (!g_on || g_typeOff) {
        if (g_st != ST_OFF) { Release(sim, true, "autopilot off"); SetState(ST_OFF, g_typeOff ? "race type disabled" : "hotkey"); }
        return;
    }
    bool nis = *(void**)A::NIS_ACTIVE != nullptr;
    if (nis || *(int*)A::GAMESTATE != 6) {
        if (g_st == ST_DRIVE || g_st == ST_RECOVER) Release(sim, false, "NIS / not in game");
        if (g_st != ST_ARMED) { g_goSeen = false; g_goT = 0; SetState(ST_ARMED, nis ? "NIS playing" : "game state"); }
        g_t = 0;
        return;
    }
    switch (g_st) {
    case ST_OFF: case ST_DONE:
        g_goSeen = false; g_goT = 0;
        SetState(ST_ARMED, "autopilot on");
        // fall through: same frame
    case ST_ARMED:
        if (cfg.forceAIEarly) SetPlayerAI(true);
        SetState(ST_WAIT_GO, "race drivable, no NIS");
        break;
    case ST_WAIT_GO: {
        float kmh = SpeedKmh(sim);
        if (!g_goSeen && (kmh >= cfg.goSpeedKmh || g_t >= cfg.goTimeoutSec)) {
            g_goSeen = true; g_goT = 0;
            Log("green light: %s (%.1f km/h after %.1f s)", kmh >= cfg.goSpeedKmh ? "car is moving" : "timeout", kmh, g_t);
        }
        if (g_goSeen && (g_goT += dt) >= cfg.startDelaySec) {
            SetPlayerAI(true);
            if (Engage(rs, ri, sim)) SetState(ST_DRIVE, MethodName(g_methodNow));
        }
        break; }
    case ST_DRIVE: {
        ((void (__cdecl*)(int))A::FN_FORCE_AI)(0);   // idempotent: keeps the AI target alive if another mod cleared it
        if (g_methodNow != g_wantMethod) {           // method hotkey pressed while driving
            RailsEnd(sim, "method switch");
            g_methodNow = g_wantMethod;
            Log("switching to %s", MethodName(g_methodNow));
        }
        if (!g_rails && !Engage(rs, ri, sim)) break;
        if (g_methodNow == 1) {
            if (!TeleportStep(ri, sim, dt)) {
                Log("teleport gave up (%d confirmed, %d skipped)%s", g_tp.confirmed, g_tp.skipped, cfg.tpFallback ? " -> rails" : "");
                RailsEnd(sim, "teleport gave up");
                g_methodNow = g_wantMethod = 0;
                if (!cfg.tpFallback) { g_on = false; Release(sim, true, "teleport gave up"); SetState(ST_OFF, "teleport gave up"); }
            }
            break;
        }
        RailsStep(sim, dt);
        if (cfg.stuckSec > 0) {
            float pct = ((FloatThisFn)A::FN_RI_GETPCT)(ri);
            if (g_bestPct < 0 || pct > g_bestPct + 1e-4f || pct < g_bestPct - 5.0f) { g_bestPct = pct; g_stuckT = 0; }
            else if ((g_stuckT += dt) >= cfg.stuckSec) {
                Log("no race progress for %.1f s (%.3f%%)", g_stuckT, pct);
                if (cfg.stuckAction == 1 && UnstickTeleport(rs, ri, sim)) { g_stuckT = 0; g_bestPct = -1; break; }
                Log("  -> recover with normal physics");
                RailsEnd(sim, "stuck");
                SetState(ST_RECOVER, "stuck");
            }
        }
        break; }
    case ST_RECOVER:
        SetPlayerAI(true);
        if (g_t >= cfg.recoverSec && Engage(rs, ri, sim)) SetState(ST_DRIVE, "recovered");
        break;
    }
}

// ------------------------------------------------------------------ hook + entry
static void __fastcall Hook_GManagerUpdate(void* self, void* /*edx*/, float dt) {
    g_origUpdate(self, dt);
    if (cfg.enabled) Tick(dt);
}
BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(mod);
    GetModuleFileNameA(mod, g_dir, MAX_PATH);
    if (char* s = strrchr(g_dir, '\\')) *s = 0;
    LoadConfig();
#if ARF_LOG
    { char lp[MAX_PATH]; snprintf(lp, sizeof lp, "%s\\NFSCAutoRaceFinisher.log", g_dir); g_log = fopen(lp, "w"); }
#endif
    ResetRace();
    Log("NFSC Auto Race Finisher " ARF_VERSION " loaded (mode=%d %s, method=%s, toggle key=0x%X, method key=0x%X, rails %.0f km/h)",
        cfg.mode, cfg.mode == 1 ? "auto" : "hotkey", cfg.method == 1 ? "teleport" : "rails", cfg.toggleKey, cfg.methodKey, cfg.speedKmh);
    if (!cfg.enabled) { Log("disabled in ini"); return TRUE; }
    if (memcmp((void*)A::FN_RS_UPDATE, "\x83\xEC\x4C\x53\x55\x56", 6) != 0 ||
        memcmp((void*)A::FN_GMANAGER_UPDATE, "\x53\x8B\x5C\x24\x08", 5) != 0) {
        Log("signature mismatch - not NFSC v1.4, staying idle");
        return TRUE;
    }
    uintptr_t cur = *(uintptr_t*)A::VT_GMANAGER_UPDATE;
    if (cur != A::FN_GMANAGER_UPDATE) Log("note: GManager::Update slot already hooked by another mod (%08X), chaining", (unsigned)cur);
    g_origUpdate = (GMUpdateFn)cur;
    DWORD old;
    VirtualProtect((void*)A::VT_GMANAGER_UPDATE, 4, PAGE_READWRITE, &old);
    *(void**)A::VT_GMANAGER_UPDATE = (void*)&Hook_GManagerUpdate;
    VirtualProtect((void*)A::VT_GMANAGER_UPDATE, 4, old, &old);
    Log("hook GManager::Update installed (vtable slot %08X)", (unsigned)A::VT_GMANAGER_UPDATE);
    return TRUE;
}
