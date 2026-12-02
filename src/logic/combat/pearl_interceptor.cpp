// Pearl Interceptor - a port of Stitch's Anti Pearl (fusion-plus stitch/src/base/moduleManager/modules/utility/):
//   lookStepPolicy.h  -> namespace L   (verbatim)
//   antiPearlPolicy.h -> namespace P   (verbatim: std::array -> C arrays, std::sort -> insertion sort, std:: math -> ucrt)
//   pearlSighting.h   -> capture / trace / thrower below (JNI instead of the visual-entity snapshot)
//   antiPearl.cpp     -> class AntiPearl (same members, same decisions, same log lines)
// Settings: src/modules/combat/pearl_interceptor.cpp.
//
// Stitch seam                                   -> Slinky
//   Update (module worker, 15 ms cadence)       -> 0  EV_TICK, once per tick at the tick head (runTick, before the
//                                                   player update): the capture, the meeting, the look, the slot
//   HealItemUse at the tick head (dueTick)      -> the same pass: a use due on this tick goes out right there through
//                                                   PlayerControllerMP.sendUseItem (syncs the held slot, C09 before
//                                                   C08). The pass runs on every head, so dueIn is always 0
//                                                   (Stitch's "tick not known" timing: use at <= kFireSlackTicks)
//   RotationTransport::SubmitSilent             -> the engine's silent rotation (put_look) + 13 EV_ROTATION flag
//   RotationService visible look                -> Entity rotation (the camera), kNormalTurnPerPass x 3 per tick
//   RotationService::HeldByOther / IsWinner     -> update_rotation_priority_peak (Bow Shot rank = 2000)
//   SentRotationLedger::LastFresh               -> 23 outbound C03 with rotation: the last look the server has
//   GameThreadCommandQueue hotbar switch        -> InventoryPlayer.currentItem on the game thread (this pass)
//   HeldItemSlotGate (one change per tick)      -> one slot write per tick by this module
//   use key released while engaged              -> 14 rightClickMouse cancelled while engaged
//   RenderOverlay (ImGui projected lines)       -> 6  EV_RENDER_WORLD GL lines
//   ConfigFile antipearl-flight.json            -> %USERPROFILE%\.slinky\antipearl-flight.json
// Not ported (Stitch-only services with no Slinky counterpart): HotbarOwnership hand-on between modules (Auto Pot,
// Clutch...), the silent transport preparation (Slinky's silent rotation needs none), Freecam gate.
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"

extern "C" ModDesc pearl_interceptor_module;
extern "C" BoolSetting pi_silent, pi_only_incoming, pi_render;
extern "C" NumSetting pi_range, pi_shots;
extern "C" unsigned char gui_gui_open;
extern "C" const char str_slinky_in_profiles[];   // ".slinky"
extern "C" void slinky_logf(const char *fmt, ...);

struct PiRot { float yaw, pitch; };
FN(PiRot, get_entity_rotation, (Jvm *jvm, jobject object));
FN(PiRot, get_silent_rotation_offset, ());
FN(PiRot, get_silent_rotation, ());
FN(void, apply_silent_rotation, (PiRot rotation));
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(unsigned char, is_silent_rotation_active, ());
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, PiRot rotation));
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, PiRot rotation));
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, PiRot target));
FN(void, java_entity_player_sp_render_arm_pitch, (Jvm *jvm, jobject object, PiRot rotation));
FN(void, java_entity_player_sp_prev_render_arm_pitch, (Jvm *jvm, jobject object, PiRot rotation));
FN(bool, entity_flags_has, (void *jvm, void *entity, int mask));   // 1 team-mate, 2 bot (Anti Bot), 4 friend
FN(double, time_now, ());
FN(int, libc_snprintf, (char *, unsigned long long, const char *, ...));
FN(void, disable_vertex_array_state, ());
FN(int, settings_path, (wchar_t **path));
FN(int, settings_path_append, (wchar_t **path, const char *suffix));
FN(int, settings_path_ensure, (wchar_t **path));
FN(int, read_text_file, (wchar_t **path, char **data));
FN(int, write_text_file, (wchar_t **path, const char *data, bool overwrite));
FN(void, free_path, (wchar_t **path));
FN(void, libc_free, (void *ptr));
FN(void *, libc_malloc, (unsigned long long n));
struct cJSON;
FN(cJSON *, cjson_parse, (const char *text));
FN(void, cjson_delete, (cJSON *object));
extern "C" unsigned rotation_priority_peak;
extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlLineWidth)(float);
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);
extern "C" void (**ptr_to_pGlDrawArrays)(unsigned, int, int);
extern "C" {
double sin(double);
double cos(double);
double atan2(double, double);
double sqrt(double);
double floor(double);
double pow(double, double);
double hypot(double, double);
float fmodf(float, float);
float sqrtf(float);
}

typedef const JNINativeInterface_ Tbl;
typedef unsigned long long u64;
typedef unsigned int u32;

// ------------------------------------------------------------------------------------------------------------
// std:: stand-ins (no C++ library in this build)
// ------------------------------------------------------------------------------------------------------------
namespace sx {
inline double fabs(double v) { return v < 0 ? -v : v; }
inline bool isfinite(double v) { return v - v == 0.0; }
inline double ceil(double v) { return -::floor(-v); }
template <class T> inline T min(T a, T b) { return b < a ? b : a; }
template <class T> inline T max(T a, T b) { return a < b ? b : a; }
template <class T> inline T clamp(T v, T lo, T hi) { return v < lo ? lo : (hi < v ? hi : v); }
inline long lround(double v) { return (long)(v < 0 ? -::floor(-v + 0.5) : ::floor(v + 0.5)); }
}

// ============================================================================================================
// lookStepPolicy.h - pure look math (angles in Minecraft degrees: yaw 0 = +Z, 90 = -X; pitch 90 = down)
// ============================================================================================================
namespace L {
static const double kPi = 3.14159265358979323846;

struct Look {
    float yaw = 0.0f;
    float pitch = 0.0f;
};

inline float Wrap180(float value) {
    value = fmodf(value, 360.0f);
    if (value >= 180.0f) value -= 360.0f;
    if (value < -180.0f) value += 360.0f;
    return value;
}

// Yaw and pitch that look from (ex, ey, ez) at (x, y, z). Straight up or down keeps currentYaw.
inline Look AnglesTo(double ex, double ey, double ez, double x, double y, double z, float currentYaw) {
    const double dx = x - ex, dy = y - ey, dz = z - ez;
    const double horizontal = sqrt(dx * dx + dz * dz);
    Look look{};
    if (horizontal < 1e-6) {
        look.yaw = currentYaw;
        look.pitch = dy < 0.0 ? 90.0f : -90.0f;
        return look;
    }
    look.yaw = (float)(atan2(-dx, dz) * 180.0 / kPi);
    look.pitch = (float)sx::clamp(atan2(-dy, horizontal) * 180.0 / kPi, -90.0, 90.0);
    return look;
}

inline float Error(const Look &a, const Look &b) {
    const float dyaw = Wrap180(a.yaw - b.yaw);
    const float dpitch = a.pitch - b.pitch;
    return sqrtf(dyaw * dyaw + dpitch * dpitch);
}

// One eased step from `from` toward `to` (most of a small turn, at most maxStep degrees of a large one).
inline Look Step(const Look &from, const Look &to, float maxStep) {
    const float dyaw = Wrap180(to.yaw - from.yaw);
    const float dpitch = to.pitch - from.pitch;
    const float error = sqrtf(dyaw * dyaw + dpitch * dpitch);
    if (error <= 0.1f) return Look{from.yaw + dyaw, to.pitch};
    const float wanted = sx::max(error * 0.65f, sx::min(error, 1.5f));
    const float step = sx::min(wanted, sx::max(1.0f, maxStep));
    const float scale = step / error;
    Look out{from.yaw + dyaw * scale, from.pitch + dpitch * scale};
    out.pitch = sx::clamp(out.pitch, -90.0f, 90.0f);
    return out;
}

// Unit look vector for a yaw/pitch (Entity.getLook).
inline void Direction(const Look &look, double &x, double &y, double &z) {
    const double yaw = look.yaw * kPi / 180.0;
    const double pitch = look.pitch * kPi / 180.0;
    x = -sin(yaw) * cos(pitch);
    y = -sin(pitch);
    z = cos(yaw) * cos(pitch);
}
}   // namespace L

// ============================================================================================================
// antiPearlPolicy.h - pure decisions: where the pearl will be, where the fireball will be, which look meets them.
// Idea and intercept model adapted from a Raven B+ community script (author unknown); the flight constants and
// their sources are documented in Stitch's antiPearlPolicy.h header (1.8.9 EntityThrowable / EntityFireball,
// Bukkit launchProjectile, BedWars1058's launch, PandaSpigot's EntityTracker).
// ============================================================================================================
namespace P {
struct Vec {
    double x = 0.0, y = 0.0, z = 0.0;
};

inline Vec Add(const Vec &a, const Vec &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec Sub(const Vec &a, const Vec &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec Scale(const Vec &a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(const Vec &a, const Vec &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double Length(const Vec &a) { return sqrt(Dot(a, a)); }
inline bool Finite(const Vec &a) { return sx::isfinite(a.x) && sx::isfinite(a.y) && sx::isfinite(a.z); }

// ---- constants ----
static const int kMaxPearlSteps = 100;          // five seconds of pearl flight
static const int kMaxShotTicks = 60;            // the projectile's flight we plan for (3 s)
static const double kEngageRange = 96.0;        // pearls looked at
static const double kMinInterceptDistance = 4.0;   // closer than this the blast reaches you
static const double kMinClearance = 0.05;       // blocks the pearl's step must go into the box
static const double kThrowerRadius = 2.5;       // launch point to a thrower's eye
static const double kOwnRadius = 3.0;           // a pearl first seen this close to you is yours
static const int kYoungPearlTicks = 10;         // 1.8.9: before its first position update
static const int kMaxOffsetTicks = 12;          // ping lead cap (600 ms)
static const double kMaxCalibration = 1.5;      // measured hitbox-centre offset cap, blocks
static const float kLookTolerance = 0.5f;

// ---- the pearl ----
struct PearlModel {
    double drag = 0.99;
    double gravity = 0.03;
    bool gravityFirst = false;   // newer versions: gravity and drag before the move
    bool marginGrows = false;    // newer versions: the entity margin grows with the pearl's age
};
static const PearlModel kPearl189{0.99, 0.03, false, false};
static const PearlModel kPearlModern{0.99, 0.03, true, true};

struct PearlState {
    Vec pos{};
    Vec motion{};
    int age = 0;
};

inline double GeometricSum(double drag, double n) {
    if (sx::fabs(1.0 - drag) < 1e-9) return n;
    return (1.0 - pow(drag, n)) / (1.0 - drag);
}

// Position after n steps (n real >= 0).
inline Vec PearlAt(const PearlModel &m, const PearlState &s, double n) {
    if (!(n > 0.0)) return s.pos;
    Vec first = s.motion;
    double g = m.gravity;
    if (m.gravityFirst) {
        first = Scale(Vec{s.motion.x, s.motion.y - m.gravity, s.motion.z}, m.drag);
        g = m.gravity * m.drag;
    }
    const double sum = GeometricSum(m.drag, n);
    const double fall = sx::fabs(1.0 - m.drag) < 1e-9 ? g * n * (n - 1.0) * 0.5 : g / (1.0 - m.drag) * (n - sum);
    return Vec{s.pos.x + first.x * sum, s.pos.y + first.y * sum - fall, s.pos.z + first.z * sum};
}

// Where the pearl was `back` steps ago (its launch point when `back` is its age).
inline Vec LaunchPoint(const PearlModel &m, const PearlState &s, int back) {
    Vec pos = s.pos;
    Vec motion = s.motion;
    for (int k = 0; k < back && k < kMaxPearlSteps; ++k) {
        if (m.gravityFirst) {
            pos = Sub(pos, motion);
            motion = Vec{motion.x / m.drag, motion.y / m.drag + m.gravity, motion.z / m.drag};
        } else {
            motion = Vec{motion.x / m.drag, (motion.y + m.gravity) / m.drag, motion.z / m.drag};
            pos = Sub(pos, motion);
        }
    }
    return pos;
}

inline double PearlMargin(const PearlModel &m, double serverAge) {
    if (!m.marginGrows) return 0.3;
    const double grown = (serverAge - 2.0) / 20.0;
    return grown < 0.0 ? 0.0 : (grown > 0.3 ? 0.3 : grown);
}

// Heading your way: the horizontal motion points at you and its line passes within kIncomingRadius of you.
static const double kIncomingRadius = 8.0;
inline bool Incoming(const Vec &eye, const PearlState &s) {
    const double dx = eye.x - s.pos.x, dz = eye.z - s.pos.z;
    const double m2 = s.motion.x * s.motion.x + s.motion.z * s.motion.z;
    if (!(dx * s.motion.x + dz * s.motion.z > 0.0) || !(m2 > 1e-9)) return false;
    const double cross = dx * s.motion.z - dz * s.motion.x;
    return cross * cross <= kIncomingRadius * kIncomingRadius * m2;
}

// ---- our projectile ----
struct ShotModel {
    double launchSpeed = 0.0;
    double accel = 0.1;
    double drag = 0.95;
    bool accelBeforeMove = false;
    bool addsShooterMotion = false;
    double halfWidth = 0.5;
    double halfHeight = 0.5;
    double centerAboveEye = 0.0;
    int itemId = 385;
};
static const ShotModel kFireCharge189{0.0, 0.1, 0.95, false, false, 0.5, 0.5, 0.5, 385};
static const ShotModel kWindCharge{1.5, 0.0, 1.0, true, true, 0.15625, 0.15625, 0.00625, 0};

inline double ShotDistance(const ShotModel &s, double m) {
    if (!(m > 0.0)) return 0.0;
    const double first = s.accelBeforeMove ? (s.launchSpeed + s.accel) * s.drag : s.launchSpeed;
    if (sx::fabs(1.0 - s.drag) < 1e-9) return first * m + s.accel * m * (m - 1.0) * 0.5;
    const double sum = GeometricSum(s.drag, m);
    return first * sum + s.accel * s.drag / (1.0 - s.drag) * (m - sum);
}

static const double kMaxLaunchSpeed = 4.0;
inline double LaunchSpeedFrom(const ShotModel &s, double speedSeen, int age) {
    if (!sx::isfinite(speedSeen) || age < 0 || !(s.drag > 0.0) || sx::fabs(1.0 - s.drag) < 1e-9) return 0.0;
    const double k = age + 1.0;
    const double kept = pow(s.drag, k);
    const double gained = s.accel * s.drag / (1.0 - s.drag) * (1.0 - kept);
    const double v0 = (speedSeen - gained) / kept;
    return v0 < 0.0 ? 0.0 : (v0 > kMaxLaunchSpeed ? kMaxLaunchSpeed : v0);
}

struct Shooter {
    Vec eye{};
    Vec motion{};
    bool onGround = true;
};

inline Vec ShooterDrift(const ShotModel &s, const Shooter &who) {
    if (!s.addsShooterMotion) return {};
    return Vec{who.motion.x, who.onGround ? 0.0 : who.motion.y, who.motion.z};
}

inline Vec ShotCenter(const ShotModel &s, const Vec &start, const Vec &dir, const Vec &drift, double j) {
    return Add(Add(start, Scale(dir, ShotDistance(s, j))), Scale(drift, j));
}

// ---- the game's hit test ----
inline double OutsideBy(const Vec &p, const Vec &c, const Vec &h) {
    const double dx = sx::fabs(p.x - c.x) - h.x, dy = sx::fabs(p.y - c.y) - h.y, dz = sx::fabs(p.z - c.z) - h.z;
    return dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
}

// The game's hit test as a margin in blocks (> 0: a hit): how far the step a -> b goes into the box, or when
// smaller how far its farther-out end lies outside it (a step that stays inside does not hit).
inline double SegmentDepth(const Vec &a, const Vec &b, const Vec &c, const Vec &h) {
    auto depthAt = [&](double t) {
        const double px = a.x + (b.x - a.x) * t, py = a.y + (b.y - a.y) * t, pz = a.z + (b.z - a.z) * t;
        const double dx = h.x - sx::fabs(px - c.x), dy = h.y - sx::fabs(py - c.y), dz = h.z - sx::fabs(pz - c.z);
        return dx < dy ? (dx < dz ? dx : dz) : (dy < dz ? dy : dz);
    };
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 40; ++i) {
        const double m1 = lo + (hi - lo) / 3.0, m2 = hi - (hi - lo) / 3.0;
        if (depthAt(m1) < depthAt(m2)) lo = m1;
        else hi = m2;
    }
    const double inside = depthAt((lo + hi) * 0.5);
    if (!(inside > 0.0)) return inside;
    const double out = sx::max(OutsideBy(a, c, h), OutsideBy(b, c, h));
    return out < inside ? out : inside;
}

// ---- one intercept problem ----
struct Problem {
    PearlModel pearl = kPearl189;
    PearlState state{};
    int landSteps = kMaxPearlSteps;
    ShotModel shot = kFireCharge189;
    double centerOffset = 0.0;
    Shooter shooter{};
    int offset = 1;
    bool youngLead = false;
    double maxRange = 30.0;
};

inline Vec ShotStart(const Problem &p) {
    return Vec{p.shooter.eye.x, p.shooter.eye.y + p.shot.centerAboveEye + p.centerOffset, p.shooter.eye.z};
}

inline double DepthForOffset(const Problem &p, const Vec &dir, int offset, int &outJ) {
    const Vec start = ShotStart(p);
    const Vec drift = ShooterDrift(p.shot, p.shooter);
    double best = -1e9;
    outJ = -1;
    for (int j = 0; j <= kMaxShotTicks; ++j) {
        const int step = offset + j;
        if (step < 0) continue;
        if (step + 1 > p.landSteps || step + 1 > kMaxPearlSteps) break;
        const Vec a = PearlAt(p.pearl, p.state, step);
        const Vec b = PearlAt(p.pearl, p.state, step + 1.0);
        const Vec c = ShotCenter(p.shot, start, dir, drift, j);
        const double margin = PearlMargin(p.pearl, p.state.age + step);
        const Vec h{p.shot.halfWidth + margin, p.shot.halfHeight + margin, p.shot.halfWidth + margin};
        const Vec mid = Scale(Add(a, b), 0.5);
        const double reach = Length(Sub(b, a)) * 0.5 + 1.8 * (h.x > h.y ? h.x : h.y);
        if (Length(Sub(c, mid)) > reach) continue;
        const double depth = SegmentDepth(a, b, c, h);
        if (depth > best) {
            best = depth;
            outJ = j;
        }
    }
    return best;
}

struct Score {
    double nominal = -1e9;
    double robust = -1e9;
    int ticks = -1;
    double distance = 0.0;
};

inline Score Evaluate(const Problem &p, const Vec &dir) {
    Score s{};
    int j = -1;
    s.nominal = DepthForOffset(p, dir, p.offset, j);
    s.ticks = j;
    if (j >= 0) s.distance = ShotDistance(p.shot, j) + Length(ShooterDrift(p.shot, p.shooter)) * j;
    double worst = s.nominal;
    const int extra = p.youngLead ? 2 : 1;
    for (int o = p.offset - 1; o <= p.offset + extra; ++o) {
        if (o == p.offset || o < 0) continue;
        int unused = -1;
        const double d = DepthForOffset(p, dir, o, unused);
        if (d < worst) worst = d;
    }
    s.robust = worst;
    return s;
}

struct Solution {
    bool ok = false;
    L::Look look{};
    Vec dir{};
    Vec start{};
    Vec aimPoint{};
    Score score{};
    double rank = 0.0;
};

inline Vec DirectionOf(const L::Look &look) {
    Vec d{};
    L::Direction(look, d.x, d.y, d.z);
    return d;
}

inline L::Look LookAlong(const Vec &dir, float currentYaw) { return L::AnglesTo(0.0, 0.0, 0.0, dir.x, dir.y, dir.z, currentYaw); }

inline bool InterceptFor(const Problem &p, double offset, double &outJ, Vec &outPoint) {
    const Vec start = ShotStart(p);
    const Vec drift = ShooterDrift(p.shot, p.shooter);
    auto gap = [&](double j) {
        const Vec target = Sub(PearlAt(p.pearl, p.state, offset + j + 0.5), Scale(drift, j));
        return Length(Sub(target, start)) - ShotDistance(p.shot, j);
    };
    double prev = gap(0.0);
    for (int j = 1; j <= kMaxShotTicks; ++j) {
        if (offset + j + 1.0 > p.landSteps || offset + j + 1.0 > kMaxPearlSteps) return false;
        const double cur = gap(j);
        if (prev > 0.0 && cur <= 0.0) {
            double lo = j - 1.0, hi = j;
            for (int i = 0; i < 24; ++i) {
                const double mid = (lo + hi) * 0.5;
                if (gap(mid) > 0.0) lo = mid;
                else hi = mid;
            }
            outJ = (lo + hi) * 0.5;
            outPoint = PearlAt(p.pearl, p.state, offset + outJ + 0.5);
            return true;
        }
        prev = cur;
    }
    return false;
}

static const int kMaxCandidates = 3;
struct Candidates {
    Solution items[kMaxCandidates];
    int count = 0;
};

inline Candidates Solve(const Problem &p, float currentYaw) {
    Candidates out{};
    if (!Finite(p.state.pos) || !Finite(p.state.motion) || !Finite(p.shooter.eye)) return out;
    const Vec start = ShotStart(p);
    const Vec drift = ShooterDrift(p.shot, p.shooter);
    for (int k = -1; k <= 1; ++k) {
        double j = 0.0;
        Vec point{};
        if (!InterceptFor(p, p.offset + k, j, point)) continue;
        const Vec aim = Sub(Sub(point, Scale(drift, j)), start);
        const double length = Length(aim);
        if (!(length > 1e-6)) continue;
        const Vec dir = Scale(aim, 1.0 / length);
        const double reach = Length(Sub(point, p.shooter.eye));
        if (reach < kMinInterceptDistance || reach > p.maxRange) continue;
        Solution s{};
        s.dir = dir;
        s.look = LookAlong(dir, currentYaw);
        s.dir = DirectionOf(s.look);
        s.score = Evaluate(p, s.dir);
        if (s.score.nominal < kMinClearance || s.score.ticks < 0) continue;
        const double robust = s.score.robust > 0.0 ? s.score.robust : 0.0;
        const double distance = s.score.distance > 3.0 ? s.score.distance : 3.0;
        s.rank = (0.5 * s.score.nominal + robust) / distance;
        s.start = start;
        s.aimPoint = ShotCenter(p.shot, start, s.dir, drift, s.score.ticks);
        s.ok = true;
        int at = out.count++;
        out.items[at] = s;
        for (; at > 0 && out.items[at].rank > out.items[at - 1].rank; --at) {
            const Solution swap = out.items[at - 1];
            out.items[at - 1] = out.items[at];
            out.items[at] = swap;
        }
    }
    return out;
}

// ---- the mid-air meeting: one point of the pearl's remaining path (PickMeeting), the latest a use can still reach
// in time that is short of the landing (over the void when known); the use goes out so the fireball arrives there
// with the pearl (a pearl that hits the fireball teleports its thrower to the meeting point) ----
static const double kShortOfLandingBlocks = 5.0;

inline bool ShotTicksFor(const ShotModel &s, double distance, double &outTicks) {
    if (!(distance >= 0.0) || ShotDistance(s, kMaxShotTicks) < distance) return false;
    double lo = 0.0, hi = kMaxShotTicks;
    for (int i = 0; i < 30; ++i) {
        const double mid = (lo + hi) * 0.5;
        if (ShotDistance(s, mid) < distance) lo = mid;
        else hi = mid;
    }
    outTicks = (lo + hi) * 0.5;
    return true;
}

struct MeetTiming {
    bool ok = false;
    double meetStep = 0.0;
    double flightTicks = 0.0;
    double slack = 0.0;   // ticks until the use is due (0: now; < 0: overdue)
    double reach = 0.0;
    Vec point{};
};

inline MeetTiming MeetAt(const Problem &p, double meetStep, bool checkReach = true) {
    MeetTiming t{};
    if (!(meetStep > 0.0) || meetStep >= p.landSteps || meetStep >= kMaxPearlSteps || !Finite(p.state.pos) ||
        !Finite(p.state.motion) || !Finite(p.shooter.eye))
        return t;
    t.meetStep = meetStep;
    t.point = PearlAt(p.pearl, p.state, meetStep);
    t.reach = Length(Sub(t.point, p.shooter.eye));
    if (checkReach && (t.reach < kMinInterceptDistance || t.reach > p.maxRange)) return t;
    const Vec drift = ShooterDrift(p.shot, p.shooter);
    if (!ShotTicksFor(p.shot, Length(Sub(t.point, ShotStart(p))), t.flightTicks)) return t;
    if (Length(drift) > 1e-9 && !ShotTicksFor(p.shot, Length(Sub(Sub(t.point, Scale(drift, t.flightTicks)), ShotStart(p))), t.flightTicks))
        return t;
    t.slack = meetStep - (p.offset + t.flightTicks);
    t.ok = sx::isfinite(t.slack);
    return t;
}

inline MeetTiming PickMeeting(const Problem &p, double lastMeetStep, double minSlack, double reserveTicks) {
    MeetTiming latest{};
    const double cap = sx::min(lastMeetStep, (double)sx::min(p.landSteps, kMaxPearlSteps) - 0.5);
    if (!sx::isfinite(cap)) return latest;
    for (int n = (int)floor(cap - 0.5); n >= 0; --n) {
        const MeetTiming t = MeetAt(p, n + 0.5);
        if (!t.ok || t.slack < minSlack) continue;
        if (!latest.ok) {
            latest = t;
            if (!(reserveTicks > 0.0)) return latest;
            continue;
        }
        if (t.slack <= latest.slack - reserveTicks) return t;
    }
    return latest;
}

inline double LastShortStep(const Problem &p, double shortBlocks) {
    if (p.landSteps >= kMaxPearlSteps) return kMaxPearlSteps - 0.5;
    const Vec land = PearlAt(p.pearl, p.state, p.landSteps);
    for (int n = p.landSteps - 1; n >= 0; --n) {
        const Vec at = PearlAt(p.pearl, p.state, n + 0.5);
        const double dx = at.x - land.x, dz = at.z - land.z;
        if (dx * dx + dz * dz >= shortBlocks * shortBlocks) return n + 0.5;
    }
    return 0.0;
}

// The aim at a meeting, tried at points up to half a step either side along the pearl's path; the one whose step
// crosses the box deepest (a tick early or late counting half) is kept.
static const int kAimShifts = 4;
inline Solution SolveMeeting(const Problem &p, const MeetTiming &t, float currentYaw) {
    Solution best{};
    if (!t.ok) return best;
    const Vec start = ShotStart(p);
    const Vec drift = ShooterDrift(p.shot, p.shooter);
    Problem onTime = p;
    onTime.offset = (int)floor(t.meetStep - t.flightTicks + 0.5);
    if (onTime.offset < 0) onTime.offset = 0;
    double bestValue = -1e18;
    for (int i = -kAimShifts; i <= kAimShifts; ++i) {
        const double at = t.meetStep + i * (0.5 / kAimShifts);
        if (!(at > 0.0)) continue;
        const Vec aim = Sub(Sub(PearlAt(p.pearl, p.state, at), Scale(drift, t.flightTicks)), start);
        const double length = Length(aim);
        if (!(length > 1e-6)) continue;
        Solution s{};
        s.look = LookAlong(Scale(aim, 1.0 / length), currentYaw);
        s.dir = DirectionOf(s.look);
        s.score = Evaluate(onTime, s.dir);
        if (s.score.nominal < kMinClearance || s.score.ticks < 0) continue;
        const double robust = s.score.robust < -0.5 ? -0.5 : (s.score.robust > 0.8 ? 0.8 : s.score.robust);
        const double value = s.score.nominal + 0.5 * robust;
        if (value <= bestValue) continue;
        bestValue = value;
        s.start = start;
        s.aimPoint = ShotCenter(p.shot, start, s.dir, drift, s.score.ticks);
        s.ok = true;
        best = s;
    }
    return best;
}

// Does a look the server already has still hit (the shot leaves with exactly that look)?
inline bool LookHits(const Problem &p, const L::Look &look, Score &out) {
    out = Evaluate(p, DirectionOf(look));
    if (out.ticks < 0 || out.nominal < kMinClearance) return false;
    const Vec point = ShotCenter(p.shot, ShotStart(p), DirectionOf(look), ShooterDrift(p.shot, p.shooter), out.ticks);
    const double reach = Length(Sub(point, p.shooter.eye));
    return reach >= kMinInterceptDistance - 1.0 && reach <= p.maxRange + 2.0;
}

// Pearl steps between the pearl you see and the server's when your projectile spawns: a round trip plus one tick.
inline int OffsetTicks(int pingMs, int extraTicks) {
    const int ping = pingMs > 0 ? pingMs : 0;
    int ticks = (ping + 25) / 50 + 1 + extraTicks;
    return ticks > kMaxOffsetTicks ? kMaxOffsetTicks : (ticks < 0 ? 0 : ticks);
}

// ---- the server's pearl from its first sight (1.8.9: the client's copy runs a move behind until 10 ticks on) ----
inline PearlState LaunchFromFirstSight(const PearlModel &m, const PearlState &s) {
    PearlState l{};
    l.pos = s.pos;
    l.motion = Vec{s.motion.x / m.drag, (s.motion.y + m.gravity) / m.drag, s.motion.z / m.drag};
    l.age = s.age - 1;
    return l;
}

inline PearlState ServerPearlAt(const PearlModel &m, const PearlState &launch, int age) {
    const double n = (double)(age - launch.age);
    PearlState s{};
    s.pos = PearlAt(m, launch, n);
    const double kept = pow(m.drag, n);
    s.motion = Vec{launch.motion.x * kept, launch.motion.y * kept - m.gravity * GeometricSum(m.drag, n), launch.motion.z * kept};
    s.age = age;
    return s;
}

static const double kLaunchMismatch = 2.5;

// ---- whose pearl ----
enum class Thrower : unsigned char { Unknown, Self, Ally, Enemy };

struct PlayerEye {
    Vec eye{};
    bool self = false;
    bool ally = false;
};

inline int GuessThrowerIndex(const Vec &launch, const PlayerEye *players, int count) {
    int best = -1;
    double bestDistance = kThrowerRadius;
    for (int i = 0; i < count; ++i) {
        const double d = Length(Sub(players[i].eye, launch)) - (players[i].self ? 0.3 : 0.0);
        if (d < bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    return best;
}

inline Thrower GuessThrower(const Vec &launch, const PlayerEye *players, int count) {
    const int best = GuessThrowerIndex(launch, players, count);
    if (best < 0) return Thrower::Unknown;
    if (players[best].self) return Thrower::Self;
    return players[best].ally ? Thrower::Ally : Thrower::Enemy;
}

// ---- pearls seen ----
static const int kMaxTracked = 16;
static const int kMissedPassLimit = 20;
static const int kFreshPearlTicks = 3;

struct Seen {
    int id = -1;
    bool skip = false;
    int shots = 0;
    u64 lastShotMs = 0;
    u32 pass = 0;
    u64 firstMs = 0;
    int missed = 0;
    bool launchKnown = false;
    PearlState launch{};
};

struct Tracker {
    Seen slots[kMaxTracked];
    u32 pass = 0;
};

inline void BeginPass(Tracker &t) {
    ++t.pass;
    if (t.pass == 0) t.pass = 1;
}

template <class Decide>
inline Seen *Observe(Tracker &t, int id, Decide &&firstSightSkip) {
    Seen *free = nullptr;
    for (Seen &s : t.slots) {
        if (s.id == id) {
            s.pass = t.pass;
            s.missed = 0;
            return &s;
        }
        if (s.id < 0) {
            if (!free || free->id >= 0) free = &s;
        } else if (s.pass != t.pass && s.missed > 0 && (!free || (free->id >= 0 && s.missed > free->missed))) {
            free = &s;
        }
    }
    if (!free) return nullptr;
    Seen fresh{};
    fresh.id = id;
    fresh.skip = firstSightSkip();
    fresh.pass = t.pass;
    *free = fresh;
    return free;
}

inline Seen *Find(Tracker &t, int id) {
    for (Seen &s : t.slots)
        if (s.id == id) return &s;
    return nullptr;
}

inline void EndPass(Tracker &t) {
    for (Seen &s : t.slots)
        if (s.id >= 0 && s.pass != t.pass && ++s.missed > kMissedPassLimit) s = Seen{};
}

inline void Reset(Tracker &t) { t = Tracker{}; }

// ---- calibration: where your own fireball's hitbox centre really started ----
struct Calibration {
    double offset = 0.0;
    int samples = 0;
};

// ---- the server's fire charge flight, learned (launch speed + acceleration; drag stays 0.95) ----
static const double kDefaultLaunchSpeed = 1.0;
static const double kDefaultAccel = 0.1;
static const double kMaxAccel = 0.5;

struct Measured {
    double value = 0.0;
    int samples = 0;
    double ring[7] = {};
};

inline void MedianOfRing(Measured &c) {
    const int n = sx::min(c.samples, 7);
    if (n <= 0) return;
    double sorted[7];
    for (int i = 0; i < n; ++i) {   // insertion sort (std::sort)
        double v = c.ring[i];
        int k = i;
        for (; k > 0 && sorted[k - 1] > v; --k) sorted[k] = sorted[k - 1];
        sorted[k] = v;
    }
    c.value = n % 2 ? sorted[n / 2] : 0.5 * (sorted[n / 2 - 1] + sorted[n / 2]);
}

inline void NoteMeasured(Measured &c, double measured) {
    if (!sx::isfinite(measured)) return;
    c.ring[c.samples % 7] = measured;
    ++c.samples;
    MedianOfRing(c);
}

struct Flight {
    Measured speed{kDefaultLaunchSpeed};
    Measured accel{kDefaultAccel};
    Measured motionSpeed{kDefaultLaunchSpeed};
};

inline ShotModel FlightModel(const Flight &f) {
    ShotModel s = kFireCharge189;
    s.launchSpeed = f.speed.samples > 0 ? f.speed.value : f.motionSpeed.value;
    s.accel = f.accel.value;
    return s;
}

// What the client shows of a fireball on a 1.8 server: the spawn point, a position every 10 ticks (found as jumps
// away from the client's own step) and a velocity packet's motion are the server's; the rest is the client's copy.
static const int kMaxFlightTracks = 8;
static const int kMaxSnaps = 3;
static const int kMinSnapMoves = 6;
static const int kMaxFlightMoves = 45;
static const int kMinFitSpan = 8;
static const double kSnapEpsilon = 0.1;
static const double kStraightCos = 0.99;

struct FlightTrack {
    int id = -1;
    u32 pass = 0;
    Vec start{};
    Vec dir{};
    bool dirKnown = false;
    int age = 0;
    Vec pos{}, motion{};
    int snaps = 0;
    int snapMoves[kMaxSnaps] = {};
    double snapDistance[kMaxSnaps] = {};
    bool pending = false;
    int pendingMoves = 0;
    Vec pendingPos{};
    bool broken = false;
    bool rejected = false;
    Vec at10{}, at20{};
    bool have10 = false, have20 = false;
};

inline void ClientFireballStep(Vec &pos, Vec &motion, const Vec &dir) {
    pos = Add(pos, motion);
    motion = Scale(Add(motion, Scale(dir, kFireCharge189.accel)), kFireCharge189.drag);
}

inline void AddSnap(FlightTrack &t, int moves, const Vec &truth) {
    if (moves < kMinSnapMoves || moves > kMaxFlightMoves) return;
    const Vec d = Sub(truth, t.start);
    const double distance = Length(d);
    if (t.dirKnown) {
        const double along = Dot(d, t.dir);
        if (along < 0.0 || Length(Sub(d, Scale(t.dir, along))) > 0.3 + 0.02 * distance) {
            t.rejected = true;
            return;
        }
    }
    if (t.snaps >= kMaxSnaps || (t.snaps > 0 && moves <= t.snapMoves[t.snaps - 1])) return;
    t.snapMoves[t.snaps] = moves;
    t.snapDistance[t.snaps] = distance;
    ++t.snaps;
}

inline void ObserveFlight(FlightTrack &t, int age, const Vec &pos, const Vec &motion) {
    if (t.rejected) return;
    const double speed = Length(motion);
    if (!t.dirKnown && speed > 0.02) {
        t.dir = Scale(motion, 1.0 / speed);
        t.dirKnown = true;
    } else if (t.dirKnown && speed > 0.05 && Dot(motion, t.dir) < kStraightCos * speed) {
        t.rejected = true;   // punched, or a curved flight
        return;
    }
    const int ticks = age - t.age;
    bool jump = false, followed = false;
    int moves = 0;
    Vec truth{};
    if (ticks < 0 || ticks > 3) {
        t.broken = true;
        t.pending = false;
    } else if (ticks == 0) {
        if (Length(Sub(pos, t.pos)) > kSnapEpsilon) {   // moved without a tick: a server position
            jump = true;
            truth = pos;
            moves = age + 1;
        }
    } else if (ticks == 1) {
        const Vec used = Sub(Scale(motion, 1.0 / kFireCharge189.drag), Scale(t.dir, t.dirKnown ? kFireCharge189.accel : 0.0));
        const Vec before = Sub(pos, used);
        if (Length(Sub(pos, Add(t.pos, t.motion))) > kSnapEpsilon && Length(Sub(before, t.pos)) > kSnapEpsilon) {
            jump = true;
            truth = before;
            moves = age;
        } else
            followed = true;
    } else {
        Vec p = t.pos, m = t.motion;
        for (int k = 0; k < ticks; ++k) ClientFireballStep(p, m, t.dir);
        if (Length(Sub(pos, p)) > kSnapEpsilon * ticks) {
            t.broken = true;
            t.pending = false;
        } else
            followed = true;
    }
    if (jump) {
        if (t.pending) {
            t.pending = false;
            t.broken = true;
        } else {
            t.pending = true;
            t.pendingMoves = moves;
            t.pendingPos = truth;
        }
    } else if (followed && t.pending) {
        t.pending = false;
        AddSnap(t, t.pendingMoves, t.pendingPos);
        t.broken = false;
    }
    if (age == 10) { t.at10 = pos; t.have10 = true; }
    if (age == 20) { t.at20 = pos; t.have20 = true; }
    t.age = age;
    t.pos = pos;
    t.motion = motion;
}

inline bool QuietTo21(const FlightTrack &t) {
    return !t.broken && !t.pending && t.have20 && t.age >= 23 && (t.snaps == 0 ? t.have10 : (t.snaps == 1 && t.snapMoves[0] <= 15));
}

inline bool FlightDone(const FlightTrack &t) {
    return t.rejected || t.age > kMaxFlightMoves || QuietTo21(t) || (t.snaps >= 2 && t.snapMoves[t.snaps - 1] - t.snapMoves[0] >= kMinFitSpan);
}

struct FlightSample {
    bool ok = false;
    bool withAccel = false;
    double speed = 0.0, accel = 0.0;
    int moves1 = 0, moves2 = 0;
};

inline FlightSample FitFlight(const FlightTrack &t, double accelNow) {
    FlightSample s{};
    if (t.rejected) return s;
    int count = 0;
    double d1 = 0.0, d2 = 0.0;
    if (t.snaps > 0) {
        s.moves1 = t.snapMoves[0];
        d1 = t.snapDistance[0];
        count = 1;
        if (t.snaps >= 2 && t.snapMoves[t.snaps - 1] - s.moves1 >= kMinFitSpan) {
            s.moves2 = t.snapMoves[t.snaps - 1];
            d2 = t.snapDistance[t.snaps - 1];
            count = 2;
        }
    } else if (QuietTo21(t)) {
        s.moves1 = 11;
        d1 = Length(Sub(t.at10, t.start));
        count = 1;
    }
    if (count == 1 && QuietTo21(t)) {
        s.moves2 = 21;
        d2 = Length(Sub(t.at20, t.start));
        count = 2;
    }
    if (count == 0) return s;
    const double drag = kFireCharge189.drag;
    auto sum = [&](int n) { return GeometricSum(drag, n); };
    auto pushed = [&](int n) { return drag / (1.0 - drag) * (n - sum(n)); };
    if (count == 2) {
        const double det = sum(s.moves1) * pushed(s.moves2) - sum(s.moves2) * pushed(s.moves1);
        if (!(sx::fabs(det) > 1e-6)) return s;
        const double v0 = (d1 * pushed(s.moves2) - d2 * pushed(s.moves1)) / det;
        const double a = (sum(s.moves1) * d2 - sum(s.moves2) * d1) / det;
        if (!(v0 >= -0.1 && v0 <= kMaxLaunchSpeed && a >= -0.02 && a <= kMaxAccel)) return s;
        s.ok = true;
        s.withAccel = true;
        s.speed = v0 < 0.0 ? 0.0 : v0;
        s.accel = a < 0.0 ? 0.0 : a;
        return s;
    }
    const double v0 = (d1 - accelNow * pushed(s.moves1)) / sum(s.moves1);
    if (!(v0 >= -0.15 && v0 <= kMaxLaunchSpeed)) return s;
    s.ok = true;
    s.speed = v0 < 0.0 ? 0.0 : v0;
    s.accel = accelNow;
    return s;
}

// False: the sample was left out (more than kMaxCalibration off the model is a mismatch, not a spawn offset).
inline bool NoteSpawn(Calibration &c, double measuredAboveEye, double modelAboveEye) {
    const double delta = measuredAboveEye - modelAboveEye;
    if (!sx::isfinite(delta) || delta > kMaxCalibration || delta < -kMaxCalibration) return false;
    const double weight = c.samples < 4 ? 1.0 / (c.samples + 1) : 0.25;
    c.offset += (delta - c.offset) * weight;
    ++c.samples;
    return true;
}
}   // namespace P

// ============================================================================================================
// JNI
// ============================================================================================================
struct J { Jvm *jvm; JNIEnv *env; Tbl *t; JIds *ids; Ctx *ctx; jobject mc, world, player; };
static inline bool exc(J &j) {
    if (j.t->ExceptionCheck(j.env)) { j.t->ExceptionClear(j.env); return true; }
    return false;
}
static inline void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }

static bool s_looked_up, s_ok;
static jclass c_pearl, c_fireball;
static jfieldID f_c03_yaw, f_c03_pitch, f_c03_rotating, f_caps, f_flying, f_creative, f_server_ip;
static jmethodID m_eye_height, m_use_item, m_player_info, m_response_time, m_server_data, m_single;

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jclass cls;
    cls = 0; c_pearl = ext_class(jvm, &cls, {"xa", "net/minecraft/entity/item/EntityEnderPearl", "net/minecraft/entity/item/EntityEnderPearl"});
    cls = 0; c_fireball = ext_class(jvm, &cls, {"ws", "net/minecraft/entity/projectile/EntityFireball", "net/minecraft/entity/projectile/EntityFireball"});
    if (ids->C03PacketPlayer) {
        ext_field(jvm, &f_c03_yaw, ids->C03PacketPlayer, {"d", "yaw", "field_149476_e"}, {"F", "F", "F"}, false);
        ext_field(jvm, &f_c03_pitch, ids->C03PacketPlayer, {"e", "pitch", "field_149473_f"}, {"F", "F", "F"}, false);
        ext_field(jvm, &f_c03_rotating, ids->C03PacketPlayer, {"h", "rotating", "field_149481_i"}, {"Z", "Z", "Z"}, false);
    }
    ext_method(jvm, &m_eye_height, ids->Entity, {"aS", "getEyeHeight", "func_70047_e"}, {"()F", "()F", "()F"}, false);
    ext_field(jvm, &f_caps, ids->EntityPlayer, {"bA", "capabilities", "field_71075_bZ"},
              {"Lwl;", "Lnet/minecraft/entity/player/PlayerCapabilities;", "Lnet/minecraft/entity/player/PlayerCapabilities;"}, false);
    cls = 0;
    jclass c_caps = ext_class(jvm, &cls, {"wl", "net/minecraft/entity/player/PlayerCapabilities", "net/minecraft/entity/player/PlayerCapabilities"});
    if (c_caps) {
        ext_field(jvm, &f_flying, c_caps, {"b", "isFlying", "field_75100_b"}, {"Z", "Z", "Z"}, false);
        ext_field(jvm, &f_creative, c_caps, {"d", "isCreativeMode", "field_75098_d"}, {"Z", "Z", "Z"}, false);
    }
    ext_method(jvm, &m_use_item, ids->PlayerControllerMP, {"a", "sendUseItem", "func_78769_a"},
               {"(Lwn;Ladm;Lzx;)Z", "(Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/world/World;Lnet/minecraft/item/ItemStack;)Z",
                "(Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/world/World;Lnet/minecraft/item/ItemStack;)Z"}, false);
    if (ids->NetHandlerPlayClient)
        ext_method(jvm, &m_player_info, ids->NetHandlerPlayClient, {"a", "getPlayerInfo", "func_175102_a"},
                   {"(Ljava/util/UUID;)Lbdc;", "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;",
                    "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;"}, false);
    if (ids->NetworkPlayerInfo)
        ext_method(jvm, &m_response_time, ids->NetworkPlayerInfo, {"c", "getResponseTime", "func_178853_c"}, {"()I", "()I", "()I"}, false);
    ext_method(jvm, &m_server_data, ids->Minecraft, {"D", "getCurrentServerData", "func_147104_D"},
               {"()Lbde;", "()Lnet/minecraft/client/multiplayer/ServerData;", "()Lnet/minecraft/client/multiplayer/ServerData;"}, false);
    ext_method(jvm, &m_single, ids->Minecraft, {"F", "isSingleplayer", "func_71356_B"}, {"()Z", "()Z", "()Z"}, false);
    cls = 0;
    jclass c_server_data = ext_class(jvm, &cls, {"bde", "net/minecraft/client/multiplayer/ServerData", "net/minecraft/client/multiplayer/ServerData"});
    if (c_server_data)
        ext_field(jvm, &f_server_ip, c_server_data, {"b", "serverIP", "field_78845_b"}, {"Ljava/lang/String;", "Ljava/lang/String;", "Ljava/lang/String;"}, false);
    exc(j);
    s_ok = c_pearl && c_fireball && f_c03_yaw && f_c03_pitch && f_c03_rotating && m_eye_height && m_use_item && f_caps && f_flying &&
           ids->C03PacketPlayer && ids->World_loadedEntityList && ids->World_playerEntities && ids->List_size && ids->List_get &&
           ids->InventoryPlayer_mainInventory && ids->InventoryPlayer_currentItem && ids->EntityPlayer_inventory &&
           ids->ItemStack_stackSize && ids->ItemStack_getItem && ids->Item_getIdFromItem && ids->Item && ids->World_rayTraceBlocks &&
           ids->Vec3 && ids->Vec3__init_ && ids->Minecraft_currentScreen && ids->Minecraft_playerController;
}

static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8.9 only (Stitch: Java::Is189, fire charge)
    if (j.t->PushLocalFrame(j.env, frame) < 0) { exc(j); return false; }
    lookup(j);
    if (!s_ok) { j.t->PopLocalFrame(j.env, 0); return false; }
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

static u64 now_ms() { return (u64)(time_now() * 1000.0); }
static P::Vec position(J &j, jobject e) {
    return P::Vec{j.t->GetDoubleField(j.env, e, j.ids->Entity_posX), j.t->GetDoubleField(j.env, e, j.ids->Entity_posY),
                  j.t->GetDoubleField(j.env, e, j.ids->Entity_posZ)};
}
static P::Vec prev_position(J &j, jobject e) {
    return P::Vec{j.t->GetDoubleField(j.env, e, j.ids->Entity_prevPosX), j.t->GetDoubleField(j.env, e, j.ids->Entity_prevPosY),
                  j.t->GetDoubleField(j.env, e, j.ids->Entity_prevPosZ)};
}
static P::Vec motion_of(J &j, jobject e) {
    return P::Vec{j.t->GetDoubleField(j.env, e, j.ids->Entity_motionX), j.t->GetDoubleField(j.env, e, j.ids->Entity_motionY),
                  j.t->GetDoubleField(j.env, e, j.ids->Entity_motionZ)};
}
static P::Vec eye_of(J &j, jobject e) {
    P::Vec p = position(j, e);
    float h = j.t->CallFloatMethod(j.env, e, m_eye_height);
    if (exc(j)) h = 1.62f;
    return P::Vec{p.x, p.y + h, p.z};
}
static bool in_world(J &j) { return j.world && j.player && j.mc; }
static bool caps_flag(J &j, jfieldID f) {
    if (!f) return false;
    jobject caps = j.t->GetObjectField(j.env, j.player, f_caps);
    if (exc(j) || !caps) return false;
    bool v = j.t->GetBooleanField(j.env, caps, f) != 0;
    del(j, caps);
    return v;
}
static bool screen_open(J &j) {
    jobject s = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_currentScreen);
    if (exc(j)) s = 0;
    bool open = s != 0;
    del(j, s);
    return open;
}

// ---- hotbar ----
static jobject inventory(J &j) { return j.t->GetObjectField(j.env, j.player, j.ids->EntityPlayer_inventory); }
static int current_slot(J &j) {
    if (!in_world(j)) return -1;
    jobject inv = inventory(j);
    if (exc(j) || !inv) return -1;
    int c = j.t->GetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem);
    del(j, inv);
    return c;
}
static void set_slot(J &j, int slot) {
    if (!in_world(j) || slot < 0 || slot > 8) return;
    jobject inv = inventory(j);
    if (exc(j) || !inv) return;
    j.t->SetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem, slot);
    exc(j);
    del(j, inv);
}
static jobject stack_in_slot(J &j, int slot) {
    if (!in_world(j) || slot < 0 || slot > 8) return 0;
    jobject inv = inventory(j);
    jobject arr = (!exc(j) && inv) ? j.t->GetObjectField(j.env, inv, j.ids->InventoryPlayer_mainInventory) : 0;
    jobject st = (!exc(j) && arr) ? j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, slot) : 0;
    if (exc(j)) st = 0;
    del(j, arr);
    del(j, inv);
    return st;
}
static int item_id(J &j, jobject st) {
    if (!st) return -1;
    jobject item = j.t->CallObjectMethod(j.env, st, j.ids->ItemStack_getItem);
    if (exc(j) || !item) return -1;
    int id = j.t->CallStaticIntMethod(j.env, j.ids->Item, j.ids->Item_getIdFromItem, item);
    if (exc(j)) id = -1;
    del(j, item);
    return id;
}
static bool is_fire_charge(J &j, jobject st) {
    if (!st) return false;
    int n = j.t->GetIntField(j.env, st, j.ids->ItemStack_stackSize);
    if (exc(j) || n <= 0) return false;
    return item_id(j, st) == P::kFireCharge189.itemId;
}

// World.rayTraceBlocks(from, to, false, false, false): true on a block hit (pearlSighting.h TraceBlocks)
static bool TraceBlocks(J &j, const P::Vec &from, const P::Vec &to) {
    if (!P::Finite(from) || !P::Finite(to) || !j.world) return false;
    jobject a = j.t->NewObject(j.env, j.ids->Vec3, j.ids->Vec3__init_, from.x, from.y, from.z);
    if (exc(j)) a = 0;
    jobject b = a ? j.t->NewObject(j.env, j.ids->Vec3, j.ids->Vec3__init_, to.x, to.y, to.z) : 0;
    if (exc(j)) b = 0;
    bool hit = false;
    if (a && b) {
        jobject mop = j.t->CallObjectMethod(j.env, j.world, j.ids->World_rayTraceBlocks, a, b, 0, 0, 0);
        if (exc(j)) mop = 0;
        hit = mop != 0;
        del(j, mop);
    }
    del(j, b);
    del(j, a);
    return hit;
}

// ---- pearlSighting.h: the projectiles in flight ----
static const int kPearlType = 4, kFireballType = 8, kCaptureLimit = 32;
struct Entity {
    int id = -1;
    int type = 0;
    P::PearlState state{};   // position (box bottom for fireballs), motion field, age
    bool ageKnown = true;
};

// Every pearl / fireball of the world's loaded entities, in the list's order. False when the capture failed or was cut
// short: it then says nothing about the pearls it did not reach.
static int capture_projectiles(J &j, Entity *out, bool &complete) {
    complete = false;
    int count = 0;
    jobject list = j.t->GetObjectField(j.env, j.world, j.ids->World_loadedEntityList);
    if (exc(j) || !list) return 0;
    int n = j.t->CallIntMethod(j.env, list, j.ids->List_size);
    if (exc(j)) { del(j, list); return 0; }
    complete = true;
    for (int i = 0; i < n; i++) {
        jobject e = j.t->CallObjectMethod(j.env, list, j.ids->List_get, i);
        if (exc(j) || !e) { complete = false; continue; }
        int type = j.t->IsInstanceOf(j.env, e, c_pearl) ? kPearlType : (j.t->IsInstanceOf(j.env, e, c_fireball) ? kFireballType : 0);
        if (!type || j.t->GetBooleanField(j.env, e, j.ids->Entity_isDead)) { del(j, e); continue; }
        if (count >= kCaptureLimit) { complete = false; del(j, e); continue; }
        Entity &x = out[count];
        x = Entity{};
        x.type = type;
        x.id = j.t->GetIntField(j.env, e, j.ids->Entity_entityId);
        x.state.pos = position(j, e);
        x.state.motion = motion_of(j, e);
        x.state.age = j.t->GetIntField(j.env, e, j.ids->Entity_ticksExisted);
        del(j, e);
        if (exc(j) || !P::Finite(x.state.pos) || !P::Finite(x.state.motion)) { complete = false; continue; }
        count++;
    }
    del(j, list);
    return count;
}

// Who threw a pearl seen for the first time: the player nearest to its launch point (friends, teammates and bots are
// allies).
static P::Thrower ThrowerOf(J &j, const Entity &pearl, const P::Vec &selfEye) {
    const int back = pearl.ageKnown ? sx::clamp(pearl.state.age, 0, P::kMaxPearlSteps) : 1;
    const P::Vec launch = P::LaunchPoint(P::kPearl189, pearl.state, back);
    P::PlayerEye players[48];
    int count = 0;
    players[count].eye = selfEye;
    players[count].self = true;
    players[count++].ally = false;
    jobject list = j.t->GetObjectField(j.env, j.world, j.ids->World_playerEntities);
    int n = (!exc(j) && list) ? j.t->CallIntMethod(j.env, list, j.ids->List_size) : 0;
    if (exc(j)) n = 0;
    for (int i = 0; i < n && count < 48; i++) {
        jobject e = j.t->CallObjectMethod(j.env, list, j.ids->List_get, i);
        if (exc(j) || !e) continue;
        if (j.t->IsSameObject(j.env, e, j.player) || j.t->GetBooleanField(j.env, e, j.ids->Entity_isDead)) { del(j, e); continue; }
        const P::Vec eye = eye_of(j, e);
        if (!P::Finite(eye) || P::Length(P::Sub(eye, launch)) > P::kThrowerRadius + 1.0) { del(j, e); continue; }
        players[count].eye = eye;
        players[count].self = false;
        players[count++].ally = entity_flags_has(j.jvm, e, 7);
        del(j, e);
    }
    del(j, list);
    return P::GuessThrower(launch, players, count);
}

// ---- the server key (Waypoints' rule: address lower case, default port dropped, "singleplayer") ----
static const char *kSinglePlayerKey = "singleplayer";
static void read_server_key(J &j, char *out, int cap) {
    out[0] = 0;
    if (!m_server_data || !m_single || !f_server_ip) return;
    jboolean single = j.t->CallBooleanMethod(j.env, j.mc, m_single);
    if (exc(j)) return;
    if (single) { libc_snprintf(out, cap, "%s", kSinglePlayerKey); return; }
    jobject sd = j.t->CallObjectMethod(j.env, j.mc, m_server_data);
    if (exc(j) || !sd) return;
    jstring ip = (jstring)j.t->GetObjectField(j.env, sd, f_server_ip);
    if (!exc(j) && ip) {
        const char *s = j.t->GetStringUTFChars(j.env, ip, 0);
        if (s) {
            int a = 0, k = 0;
            while (s[a] == ' ' || s[a] == '\t') a++;
            for (; s[a] && k < cap - 1; a++) {
                char c = s[a];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (c == '"' || c == '\\' || (unsigned char)c < 0x20) continue;   // never in an address; keeps the JSON plain
                out[k++] = c;
            }
            while (k > 0 && (out[k - 1] == ' ' || out[k - 1] == '.' || out[k - 1] == '\t')) k--;
            out[k] = 0;
            const char *port = ":25565";
            if (k > 6) {
                bool same = true;
                for (int i = 0; i < 6; i++) same = same && out[k - 6 + i] == port[i];
                if (same) out[k - 6] = 0;
            }
            j.t->ReleaseStringUTFChars(j.env, ip, s);
        }
        exc(j);
    }
    del(j, ip);
    del(j, sd);
}

// Your ping: NetworkPlayerInfo.getResponseTime of the local player (CommonData::ping)
static int own_ping(J &j) {
    if (!m_player_info || !m_response_time || !j.ids->Minecraft_getNetHandler || !j.ids->Entity_uniqueId) return 0;
    jobject nh = j.t->CallObjectMethod(j.env, j.mc, j.ids->Minecraft_getNetHandler);
    if (exc(j)) nh = 0;
    jobject uuid = nh ? j.t->GetObjectField(j.env, j.player, j.ids->Entity_uniqueId) : 0;
    if (exc(j)) uuid = 0;
    jobject info = uuid ? j.t->CallObjectMethod(j.env, nh, m_player_info, uuid) : 0;
    if (exc(j)) info = 0;
    int ping = 0;
    if (info) {
        int r = j.t->CallIntMethod(j.env, info, m_response_time);
        if (!exc(j)) ping = r > 0 ? r : 0;
    }
    del(j, info);
    del(j, uuid);
    del(j, nh);
    return ping;
}

// ---- the silent look (the engine's silent rotation: the camera stays) ----
static const unsigned PI_PRIORITY = 2000;   // Stitch Priority::BowShot; Slinky's Auto Aim rank
static const unsigned PI_RETURN_PRIORITY = 1;   // Stitch: the walk-back goes out at Priority::Default
static bool s_rotating, s_rotated_last;
static bool s_returning;   // the silent look is walking back to the camera (one step a tick)
static bool s_in_update;   // inside AntiPearl::Update: a stop leaves the release to the walk-back

// ---- the sent look (slot 23; SentRotationLedger): the last C03 with a rotation is the look the server has ----
static volatile float s_sent_yaw, s_sent_pitch;
static volatile unsigned char s_sent_have, s_sent_silent;

// Stitch silentRotationGrid.h: every silent look is the last sent look plus whole mouse counts at the player's
// sensitivity (EntityRenderer: f = s * 0.6 + 0.2, degrees per count f^3 * 8 * 0.15), in the sent look's 360-degree
// frame. Without it the solver's -180..180 yaw over an unwrapped player yaw jumps by a multiple of 360 between two
// packets (Grim AimModulo360) and the turn is off the mouse grid.
static float mouse_step(J &j) {
    float s = 0.5f;
    if (j.ids->Minecraft_gameSettings && j.ids->GameSettings_mouseSensitivity) {
        jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
        if (!exc(j) && gs) s = j.t->GetFloatField(j.env, gs, j.ids->GameSettings_mouseSensitivity);
        exc(j);
        del(j, gs);
    }
    if (!sx::isfinite(s)) s = 0.5f;
    s = sx::clamp(s, 0.0f, 1.0f);
    const double f = s * 0.6 + 0.2;
    return (float)(f * f * f * 8.0 * 0.15);
}
static PiRot sent_base(J &j) { return s_sent_have ? PiRot{s_sent_yaw, s_sent_pitch} : get_entity_rotation(j.jvm, j.player); }
static PiRot snap_look(const PiRot &want, const PiRot &base, float step) {
    if (!(step > 1.0e-4f) || !sx::isfinite(want.yaw + want.pitch) || !sx::isfinite(base.yaw + base.pitch)) return want;
    const double dy = L::Wrap180(want.yaw - base.yaw), dp = (double)want.pitch - base.pitch;
    PiRot out;
    out.yaw = (float)(base.yaw + floor(dy / step + 0.5) * step);
    out.pitch = (float)sx::clamp(base.pitch + floor(dp / step + 0.5) * step, -90.0, 90.0);
    return out;
}
// The look put on the player for this tick's C03 (snapped); returns what was put.
static PiRot put_look(J &j, float yaw, float pitch) {
    const PiRot r = snap_look(PiRot{yaw, pitch}, sent_base(j), mouse_step(j));
    PiRot cam = is_silent_rotation_active() ? get_silent_rotation() : get_entity_rotation(j.jvm, j.player);
    apply_player_rotation(j.ctx, true, 1, 0, cam);
    PiRot off = get_silent_rotation_offset();
    if (off.yaw != 0.0f || off.pitch != 0.0f) apply_silent_rotation(PiRot{-off.yaw, -off.pitch});
    set_entity_rotation(j.jvm, j.player, r);
    set_entity_prev_rotation(j.jvm, j.player, r);
    java_entity_player_sp_prev_render_arm_pitch(j.jvm, j.player, r);
    java_entity_player_sp_render_arm_pitch(j.jvm, j.player, r);
    exc(j);
    return r;
}
static void release_look(J &j) {
    if (!is_silent_rotation_active() || !j.player) return;
    PiRot cam = get_silent_rotation();
    apply_player_rotation(j.ctx, true, 0, 0, cam);
    apply_player_rotation(j.ctx, false, 0, 0, cam);
    exc(j);
}
static PiRot camera_look(J &j) { return is_silent_rotation_active() ? get_silent_rotation() : get_entity_rotation(j.jvm, j.player); }

// Stitch SilentRotationGrid::ReturnStep (OpenB4 smooth return): after the shot the server look walks back to the
// camera, each tick closing 7 degrees of yaw and 3 of pitch plus 75 % of the rest, at most 30 degrees a step; false
// once the step would end within 3 degrees of the camera (the camera's own look goes out then).
static bool return_step(const PiRot &last, const PiRot &camera, PiRot &out) {
    if (!sx::isfinite(last.yaw + last.pitch) || !sx::isfinite(camera.yaw + camera.pitch)) return false;
    auto close = [](double delta, double fl) {
        const double size = sx::fabs(delta);
        if (!(size > fl)) return delta;
        const double v = (size - fl) * 0.75 + fl;
        return delta < 0 ? -v : v;
    };
    const double dy = L::Wrap180(camera.yaw - last.yaw), dp = (double)camera.pitch - last.pitch;
    double sy = close(dy, 7.0), sp = close(dp, 3.0);
    if (sx::fabs(dy - sy) <= 3.0 && sx::fabs(dp - sp) <= 3.0) return false;
    const double length = sqrt(sy * sy + sp * sp);
    if (length > 30.0) { sy *= 30.0 / length; sp *= 30.0 / length; }
    out.yaw = (float)(last.yaw + sy);
    out.pitch = (float)sx::clamp(last.pitch + sp, -90.0, 90.0);
    return true;
}
// One tick of the walk-back (tick head, after Update). true: still walking (the silent look stays on this tick).
static bool walk_back(J &j) {
    if (!is_silent_rotation_active()) return false;   // already released (another module or the engine)
    if (!s_sent_have || j.t->GetBooleanField(j.env, j.player, j.ids->Entity_isDead)) {
        exc(j);
        if (rotation_priority_peak <= PI_PRIORITY) release_look(j);
        return false;
    }
    // A look ranked above the walk-back holds this tick: it owns the silent rotation now and gives it back itself.
    if (!update_rotation_priority_peak(PI_RETURN_PRIORITY)) return false;
    PiRot step;
    if (!return_step(sent_base(j), get_silent_rotation(), step)) {
        release_look(j);
        return false;
    }
    put_look(j, step.yaw, step.pitch);
    return true;
}

// ============================================================================================================
// antiPearl.cpp
// ============================================================================================================
static const u64 kSwitchTimeoutMs = 400;
static const u64 kSlotSettleMs = 0;
static const u64 kRestoreWaitMs = 500;
static const u64 kNoSolutionGraceMs = 400;
static const u64 kNotWinnerLimitMs = 300;
static const u64 kHotbarReadMs = 250;
static const u64 kNoChargeNoticeMs = 15000;
static const u64 kWatchGraceMs = 1000;
static const u64 kRetraceMs = 1000;
static const double kRetraceDeviation = 0.3;
static const double kMinPearlSpeed = 0.05;
static const float kNormalTurnPerPass = 45.0f;   // Normal mode: camera degrees per Stitch worker pass (15 ms)
static const int kPassesPerTick = 3;             // Stitch's passes in one 50 ms tick: this pass runs once a tick
static const double kPrepSlackTicks = 2.5;
static const double kTurnSlackTicks = 1.0;
static const double kEngageSlackTicks = 6.0;
static const double kFireSlackTicks = 0.5;
static const double kLateSlackTicks = 0.75;
static const int kShotDelayFastMs = 150;
static const int kShotDelayMs = 550;
static const int kPickAttempts = 8;
static const bool kAutoSwitch = true;
static const int kDrawPoints = 40;
static const int kMaxServers = 32;

enum class Phase : unsigned char { Idle, Aim, Fire };

struct Landing {
    int id = -1;
    P::PearlState origin{};
    int landAge = 0;
    u64 tracedMs = 0;
    bool intoVoid = false;
    int voidAge = -1;
};
struct Meeting {
    int pearlId = -1;
    int shots = 0;
    double age = 0.0;
};
struct Drawing {
    bool valid = false;
    u64 atMs = 0;
    int pathCount = 0;
    P::Vec path[kDrawPoints];
    bool haveShot = false;
    P::Vec shotStart{}, aimPoint{};
};
struct PendingUse { u64 ms = 0; int tick = -1; bool quick = false; };
struct ShotTrace {
    int pearlId = -1, fireballId = -1;
    P::Vec point{}, landing{}, pearlPos{}, fireballPos{}, fireballMotion{};
    bool fireballSeen = false;
    u64 firedMs = 0, fireballGoneMs = 0;
    double slack = 0.0;
    double closest = -1.0;
};
struct ServerFlight { bool used = false; char key[96] = {}; P::Flight flight{}; };

static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool Saved(const char *key) { return key[0] && !seq(key, kSinglePlayerKey); }
static void scopy(char *d, int cap, const char *s) { int i = 0; for (; s[i] && i < cap - 1; i++) d[i] = s[i]; d[i] = 0; }

class AntiPearl {
public:
    P::Tracker m_tracker{};
    P::Calibration m_calibration{};
    Landing m_landing{};
    Meeting m_meet{};
    Phase m_phase = Phase::Idle;
    int m_targetId = -1;
    u64 m_watchSinceMs = 0;
    u64 m_noSolutionSinceMs = 0, m_notWinnerSinceMs = 0, m_phaseSinceMs = 0;
    u64 m_switchQueuedMs = 0, m_slotReadyMs = 0, m_hotbarReadMs = 0, m_noChargeNoticeMs = 0;
    int m_firedId = -1, m_fireSlot = -1, m_savedSlot = -1, m_expectedSlot = -1;
    int m_restoreSlot = -1, m_restoreFrom = -1;
    u64 m_restoreSinceMs = 0;
    bool m_silent = true, m_silentModeLast = true, m_silentPublished = false, m_visiblePublished = false;
    bool m_useKeyHeld = false, m_haveLook = false;
    u64 m_engagedMs = 0;
    const char *m_waitReason = "the look";
    double m_lastSentDepth = -1e9;
    int m_noteId = -1;
    bool m_noteEngaged = false, m_noteHave = false;
    char m_noteText[256] = {};
    L::Look m_look{};
    u64 m_shotAtMs = 0;
    int m_shotGapMs = kShotDelayFastMs;
    PendingUse m_pendingUses[2];
    u64 m_useSentMs = 0;
    P::Vec m_shotEye{}, m_shotDir{};
    int m_calibratedIds[4] = {-1, -1, -1, -1};
    int m_calibratedNext = 0;
    P::Flight m_flight{};
    char m_serverKey[96] = {};
    bool m_serverRead = false;
    ServerFlight m_flights[kMaxServers];
    bool m_flightsLoaded = false;
    double m_flightLoggedSpeed = -1.0, m_flightLoggedAccel = -1.0;
    P::FlightTrack m_flightTracks[P::kMaxFlightTracks];
    u32 m_flightPass = 0;
    int m_speedIds[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int m_speedNext = 0;
    double m_speedLogged = -1.0;
    double m_delayMs = 0.0;
    int m_delaySamples = 0;
    double m_delayRing[5] = {};
    int m_delayNext = 0;
    int m_useTick = -1;
    int m_leadRing[5] = {};
    int m_leadNext = 0, m_leadSamples = 0, m_leadTicks = 0;
    ShotTrace m_trace{};
    Drawing m_drawing{};
    int m_slotWriteTick = -1;   // HeldItemSlotGate: one held-item change per tick
    int m_tick = 0;             // this module's pass count (one per game tick)
    jweak m_worldWeak = 0;

    void ResetState();
    P::ShotModel ShotNow() const { return P::FlightModel(m_flight); }
    void UseServer(const char *key);
    void NoteFlight(P::FlightTrack &track);
    void SaveFlights();
    int LeadTicks(int pingMs) const;
    void Stop(J *j, bool restore, const char *reason, bool lastChance = false);
    void SettleShot(u64 now, int appliedTick);
    bool FinishRestore(J &j, u64 now);
    void StopLate(J *j, u64 now, const P::MeetTiming &useNow);
    void Note(const char *why, int age, int landSteps, int ping);
    void FlushNote();
    bool QueueSlotBack(J &j, int slot, int from, bool force);
    void ReleaseLook(J *j);
    void TraceOutcome(u64 now, bool pearlSeen, bool fireballSeen);
    void Update(J &j);
    P::Flight *Stored(const char *key, bool create);
};
static AntiPearl s_ap;

void AntiPearl::ResetState() {
    P::Reset(m_tracker);
    m_landing = Landing{};
    m_meet = Meeting{};
    m_phase = Phase::Idle;
    m_targetId = -1;
    m_noSolutionSinceMs = m_notWinnerSinceMs = m_phaseSinceMs = 0;
    m_switchQueuedMs = m_slotReadyMs = m_hotbarReadMs = 0;
    m_fireSlot = m_savedSlot = m_expectedSlot = -1;
    m_haveLook = false;
    m_shotAtMs = m_useSentMs = 0;
    m_shotGapMs = kShotDelayFastMs;
    m_pendingUses[0] = m_pendingUses[1] = PendingUse{};
    m_restoreSlot = m_restoreFrom = -1;
    m_restoreSinceMs = 0;
    m_delayMs = 0.0;
    m_delaySamples = 0;
    m_delayNext = 0;
    m_leadSamples = 0;
    m_leadNext = 0;
    m_leadTicks = 0;
    m_useTick = -1;
    m_trace = ShotTrace{};
    // Entity ids start over in the next world; the learned flight (m_flight) stays.
    for (P::FlightTrack &t : m_flightTracks) t = P::FlightTrack{};
    m_drawing = Drawing{};
}

// ---- the fireball flight per server (antipearl-flight.json in .slinky) ----
static bool flight_file(wchar_t **out) {
    wchar_t *p = 0;
    if (settings_path(&p)) return false;
    if (settings_path_append(&p, str_slinky_in_profiles) || settings_path_ensure(&p) || settings_path_append(&p, "antipearl-flight.json")) {
        free_path(&p);
        return false;
    }
    *out = p;
    return true;
}
struct JNode { JNode *next, *prev, *child; int type; char *valuestring; int valueint; double valuedouble; char *string; };   // cJSON
static JNode *jget(JNode *o, const char *name) {
    if (!o) return 0;
    for (JNode *c = o->child; c; c = c->next)
        if (c->string && seq(c->string, name)) return c;
    return 0;
}
// False for anything unusable (the server is then dropped, not half read).
static bool read_measured(JNode *o, P::Measured &m, double lo, double hi) {
    JNode *samples = jget(o, "samples"), *ring = jget(o, "ring");
    if (!samples || !ring || !(ring->type & 32)) return false;   // cJSON_Array
    m.samples = (int)samples->valuedouble;
    if (m.samples < 0) return false;
    int i = 0;
    for (JNode *c = ring->child; c; c = c->next, i++) {
        if (i >= 7) return false;
        m.ring[i] = c->valuedouble;
        if (i < m.samples && !(m.ring[i] >= lo && m.ring[i] <= hi)) return false;
    }
    if (i != 7) return false;
    P::MedianOfRing(m);
    return true;
}
P::Flight *AntiPearl::Stored(const char *key, bool create) {
    for (ServerFlight &s : m_flights)
        if (s.used && seq(s.key, key)) return &s.flight;
    if (!create) return 0;
    for (ServerFlight &s : m_flights)
        if (!s.used) {
            s.used = true;
            scopy(s.key, sizeof s.key, key);
            s.flight = P::Flight{};
            return &s.flight;
        }
    return 0;
}

void AntiPearl::UseServer(const char *key) {
    if (!m_flightsLoaded) {
        m_flightsLoaded = true;
        wchar_t *path;
        if (flight_file(&path)) {
            char *data = 0;
            if (!read_text_file(&path, &data) && data) {
                JNode *root = (JNode *)cjson_parse(data);
                libc_free(data);
                JNode *servers = jget(root, "servers");
                int loaded = 0;
                if (root && servers) {
                    for (JNode *v = servers->child; v; v = v->next) {
                        P::Flight flight{};
                        if (v->string && read_measured(jget(v, "speed"), flight.speed, 0.0, P::kMaxLaunchSpeed) &&
                            read_measured(jget(v, "accel"), flight.accel, 0.0, P::kMaxAccel) &&
                            read_measured(jget(v, "motion"), flight.motionSpeed, 0.0, P::kMaxLaunchSpeed)) {
                            if (P::Flight *slot = Stored(v->string, true)) { *slot = flight; loaded++; }
                        }
                    }
                    slinky_logf("Pearl Interceptor: fireball flights of %d server(s) loaded", loaded);
                } else {
                    slinky_logf("Pearl Interceptor: antipearl-flight.json could not be read; starting over");
                }
                if (root) cjson_delete((cJSON *)root);
            }
            free_path(&path);
        }
    }
    if (m_serverRead && seq(key, m_serverKey)) return;   // another world on the same server: keep what it learned
    if (m_serverRead)
        if (P::Flight *old = Stored(m_serverKey, true)) *old = m_flight;
    m_serverRead = true;
    scopy(m_serverKey, sizeof m_serverKey, key);
    P::Flight *found = Stored(key, false);
    m_flight = found ? *found : P::Flight{};
    for (P::FlightTrack &t : m_flightTracks) t = P::FlightTrack{};
    for (int &id : m_speedIds) id = -1;
    m_speedLogged = -1.0;
    const P::ShotModel shot = ShotNow();
    m_flightLoggedSpeed = shot.launchSpeed;
    m_flightLoggedAccel = shot.accel;
    const char *name = key[0] ? key : "(address unknown)";
    if (m_flight.speed.samples > 0)
        slinky_logf("Pearl Interceptor: server %s: fireball flight from %d earlier fireball(s): launch %.2f, acceleration %.3f blocks per tick",
                    name, m_flight.speed.samples, shot.launchSpeed, shot.accel);
    else
        slinky_logf("Pearl Interceptor: server %s: no fireball flight measured here yet; launch %.2f, acceleration %.3f (BedWars1058's) until one is",
                    name, shot.launchSpeed, shot.accel);
}

void AntiPearl::NoteFlight(P::FlightTrack &track) {
    const P::FlightSample sample = P::FitFlight(track, m_flight.accel.value);
    if (!sample.ok) return;
    P::NoteMeasured(m_flight.speed, sample.speed);
    if (sample.withAccel) {
        P::NoteMeasured(m_flight.accel, sample.accel);
        slinky_logf("Pearl Interceptor: fireball %d flew launch %.2f, acceleration %.3f (server positions after %d and %d moves)", track.id,
                    sample.speed, sample.accel, sample.moves1, sample.moves2);
    } else {
        slinky_logf("Pearl Interceptor: fireball %d flew launch %.2f at acceleration %.3f (server position after %d moves)", track.id,
                    sample.speed, sample.accel, sample.moves1);
    }
    const P::ShotModel shot = ShotNow();
    if (m_flight.speed.samples > 1 && sx::fabs(shot.launchSpeed - m_flightLoggedSpeed) <= 0.05 && sx::fabs(shot.accel - m_flightLoggedAccel) <= 0.01)
        return;
    m_flightLoggedSpeed = shot.launchSpeed;
    m_flightLoggedAccel = shot.accel;
    slinky_logf("Pearl Interceptor: fireballs on %s now planned at launch %.2f, acceleration %.3f blocks per tick (%.1f blocks in 20 ticks; "
                "%d fireball(s), %d with acceleration)", m_serverKey[0] ? m_serverKey : "this server", shot.launchSpeed, shot.accel,
                P::ShotDistance(shot, 20.0), m_flight.speed.samples, m_flight.accel.samples);
    SaveFlights();
}

static int append_measured(char *out, int cap, int at, const char *name, const P::Measured &m) {
    at += libc_snprintf(out + at, at < cap ? cap - at : 0, "\"%s\": {\"samples\": %d, \"ring\": [%.17g, %.17g, %.17g, %.17g, %.17g, %.17g, %.17g]}",
                        name, m.samples, m.ring[0], m.ring[1], m.ring[2], m.ring[3], m.ring[4], m.ring[5], m.ring[6]);
    return at;
}
void AntiPearl::SaveFlights() {
    if (!Saved(m_serverKey)) return;
    if (P::Flight *slot = Stored(m_serverKey, true)) *slot = m_flight;
    const int cap = 64 * 1024;
    char *text = (char *)libc_malloc(cap);
    if (!text) return;
    int at = libc_snprintf(text, cap, "{\n  \"version\": 1,\n  \"servers\": {");
    bool first = true;
    for (const ServerFlight &s : m_flights) {
        if (!s.used || !Saved(s.key) || (s.flight.speed.samples <= 0 && s.flight.motionSpeed.samples <= 0)) continue;
        if (at >= cap - 1024) break;
        at += libc_snprintf(text + at, cap - at, "%s\n    \"%s\": {", first ? "" : ",", s.key);
        first = false;
        at = append_measured(text, cap, at, "speed", s.flight.speed);
        at += libc_snprintf(text + at, cap - at, ", ");
        at = append_measured(text, cap, at, "accel", s.flight.accel);
        at += libc_snprintf(text + at, cap - at, ", ");
        at = append_measured(text, cap, at, "motion", s.flight.motionSpeed);
        at += libc_snprintf(text + at, cap - at, "}");
    }
    if (at < cap - 16) libc_snprintf(text + at, cap - at, "\n  }\n}\n");
    bool ok = false;
    wchar_t *path;
    if (at < cap - 16 && flight_file(&path)) {
        ok = write_text_file(&path, text, true) == 0;
        free_path(&path);
    }
    libc_free(text);
    if (!ok) slinky_logf("Pearl Interceptor: could not write antipearl-flight.json; the learned flight lasts until unload");
}

int AntiPearl::LeadTicks(int pingMs) const {
    // Measured in ticks on your own shots (the median of the last 5), else the use-to-fireball delay (+1: a use from
    // the head goes out a tick after the capture it was planned on), else the tab ping.
    if (m_leadSamples > 0) return m_leadTicks;
    if (m_delaySamples > 0) return sx::clamp((int)floor(m_delayMs / 50.0 + 0.5) + 1, 0, P::kMaxOffsetTicks);
    return P::OffsetTicks(pingMs, 0);
}

void AntiPearl::ReleaseLook(J *j) {
    // In the tick pass the walk-back gives the look back (pearl_interceptor_on_tick); elsewhere (off, unload) now.
    if (m_silentPublished && j && s_rotated_last && !s_in_update) release_look(*j);
    m_silentPublished = false;
    m_visiblePublished = false;
    m_haveLook = false;
}

bool AntiPearl::QueueSlotBack(J &j, int slot, int from, bool force) {
    // One held-item change per tick; `force` does it anyway (no later pass to retry in). Dropped when another slot
    // than `from` is selected by now: a slot the player picked stays theirs.
    if (slot < 0 || slot > 8 || from < 0 || from > 8) return true;
    if (!force && m_slotWriteTick == m_tick) return false;
    m_slotWriteTick = m_tick;
    if (current_slot(j) == from) set_slot(j, slot);
    return true;
}

// The applied use, counted (Stitch PollShot, Status::Applied): this port uses the item in the pass itself.
void AntiPearl::SettleShot(u64 now, int appliedTick) {
    if (m_phase == Phase::Fire) m_phase = Phase::Aim;
    const bool quick = m_shotAtMs && now - m_shotAtMs < (u64)kShotDelayMs;
    m_shotAtMs = now;
    m_useSentMs = now;
    m_useTick = appliedTick;
    m_pendingUses[0] = m_pendingUses[1];
    m_pendingUses[1] = PendingUse{m_useSentMs, m_useTick, quick};
    if (P::Seen *fired = P::Find(m_tracker, m_firedId)) {
        ++fired->shots;
        fired->lastShotMs = now;
        slinky_logf("Pearl Interceptor: shot %d at pearl %d", fired->shots, m_firedId);
    }
}

void AntiPearl::Stop(J *j, bool restore, const char *reason, bool lastChance) {
    const bool engaged = m_phase != Phase::Idle;
    if (!engaged && !m_silentPublished && !m_visiblePublished && !m_useKeyHeld) return;
    const u64 now = now_ms();
    if (restore && j && m_savedSlot >= 0 && m_fireSlot >= 0 && m_savedSlot != m_fireSlot) {
        const int held = current_slot(*j);
        if (held == m_fireSlot || (lastChance && held < 0)) {
            if (!QueueSlotBack(*j, m_savedSlot, m_fireSlot, lastChance)) {
                // This tick already had a held-item change: the next passes switch back (FinishRestore).
                m_restoreSlot = m_savedSlot;
                m_restoreFrom = m_fireSlot;
                m_restoreSinceMs = now;
            }
        }
    }
    ReleaseLook(j);
    m_useKeyHeld = false;   // the use key is the physical button's again
    if (reason && engaged) slinky_logf("Pearl Interceptor: stopped (%s)", reason);
    m_phase = Phase::Idle;
    m_targetId = -1;
    m_savedSlot = m_expectedSlot = -1;
    m_switchQueuedMs = m_slotReadyMs = m_noSolutionSinceMs = m_notWinnerSinceMs = 0;
}

void AntiPearl::Note(const char *why, int age, int landSteps, int ping) {
    if (m_noteEngaged || m_noteHave) return;
    const P::ShotModel shot = ShotNow();
    libc_snprintf(m_noteText, sizeof m_noteText, "%s; at age %d, %d ticks before it lands, lead %d ticks, fireball launch %.2f, acceleration %.3f",
                  why, age, landSteps, LeadTicks(ping), shot.launchSpeed, shot.accel);
    m_noteHave = true;
}

void AntiPearl::FlushNote() {
    if (m_noteId >= 0 && !m_noteEngaged && m_noteHave) slinky_logf("Pearl Interceptor: pearl %d got no shot (%s)", m_noteId, m_noteText);
    m_noteId = -1;
    m_noteEngaged = false;
    m_noteHave = false;
}

void AntiPearl::StopLate(J *j, u64 now, const P::MeetTiming &useNow) {
    char reason[200];
    if (m_lastSentDepth > -1e8)
        libc_snprintf(reason, sizeof reason, "too late to meet the pearl in the air: %llu ms after engaging, waiting for %s "
                      "(use due %.1f ticks ago; the sent look's depth %.2f)", now - m_engagedMs, m_waitReason, -useNow.slack, m_lastSentDepth);
    else
        libc_snprintf(reason, sizeof reason, "too late to meet the pearl in the air: %llu ms after engaging, waiting for %s (use due %.1f ticks ago)",
                      now - m_engagedMs, m_waitReason, -useNow.slack);
    Stop(j, true, reason);
}

bool AntiPearl::FinishRestore(J &j, u64 now) {
    if (m_restoreSlot < 0) return true;
    const bool giveUp = now - m_restoreSinceMs > kRestoreWaitMs;
    if (current_slot(j) == m_restoreFrom && !QueueSlotBack(j, m_restoreSlot, m_restoreFrom, giveUp)) return false;
    m_restoreSlot = m_restoreFrom = -1;
    m_restoreSinceMs = 0;
    return true;
}

// How the shot went, for the log: the nearest the fireball and the pearl came, and where the pearl ended.
void AntiPearl::TraceOutcome(u64 now, bool pearlSeen, bool fireballSeen) {
    ShotTrace &t = m_trace;
    if (t.pearlId < 0) return;
    if (t.fireballId >= 0 && !fireballSeen && t.fireballGoneMs == 0) t.fireballGoneMs = now;
    if (pearlSeen && fireballSeen) {
        const P::Vec center{t.fireballPos.x, t.fireballPos.y + P::kFireCharge189.halfHeight, t.fireballPos.z};
        const double apart = P::Length(P::Sub(t.pearlPos, center));
        if (t.closest < 0.0 || apart < t.closest) t.closest = apart;
    }
    if (pearlSeen && now - t.firedMs < 8000) return;
    const double fromMeeting = P::Length(P::Sub(t.pearlPos, t.point));
    const double shortOfLanding = hypot(t.pearlPos.x - t.landing.x, t.pearlPos.z - t.landing.z);
    const char *ended = shortOfLanding > 2.0 ? "in mid-air" : "at its landing spot";
    if (t.fireballId < 0)
        slinky_logf("Pearl Interceptor: pearl %d ended %s, last seen %.1f blocks from the meeting point and %.1f short of its landing; "
                    "your fireball was not seen (use due in %.1f ticks at the shot)", t.pearlId, ended, fromMeeting, shortOfLanding, t.slack);
    else if (t.closest < 0.0)
        slinky_logf("Pearl Interceptor: pearl %d ended %s, last seen %.1f blocks from the meeting point and %.1f short of its landing; "
                    "your fireball and the pearl were never seen at once (use due in %.1f ticks at the shot)", t.pearlId, ended, fromMeeting,
                    shortOfLanding, t.slack);
    else
        slinky_logf("Pearl Interceptor: pearl %d ended %s, last seen %.1f blocks from the meeting point and %.1f short of its landing; "
                    "your fireball came within %.2f blocks of it as seen%s (use due in %.1f ticks at the shot)", t.pearlId, ended, fromMeeting,
                    shortOfLanding, t.closest, t.fireballGoneMs != 0 && t.fireballGoneMs < now ? ", then burst" : "", t.slack);
    t = ShotTrace{};
}

static bool world_changed(J &j, jweak &weak) {   // a different World object than last pass (StateLeaseService generation)
    if (weak && j.t->IsSameObject(j.env, weak, j.world)) return false;
    bool had = weak != 0;
    if (weak) j.t->DeleteWeakGlobalRef(j.env, weak);
    weak = j.t->NewWeakGlobalRef(j.env, j.world);
    exc(j);
    return had;
}

void AntiPearl::Update(J &j) {
    const u64 now = now_ms();
    ++m_tick;
    s_rotating = false;

    const bool newWorld = world_changed(j, m_worldWeak);
    if (newWorld) {
        Stop(nullptr, false, "world changed");
        ResetState();
        m_watchSinceMs = now;
        s_sent_have = 0;
    }
    if (!in_world(j) || j.t->GetBooleanField(j.env, j.player, j.ids->Entity_isDead)) {
        Stop(&j, false, "world not readable");
        return;
    }
    // Which server: its learned fireball flight (read once per world; the same server keeps it).
    static bool s_server_due = true;
    if (newWorld || s_server_due) {
        s_server_due = false;
        char key[96];
        read_server_key(j, key, sizeof key);
        UseServer(key);
    }
    if (!FinishRestore(j, now)) return;
    const bool focused = j.ids->Minecraft_inGameHasFocus ? j.t->GetBooleanField(j.env, j.mc, j.ids->Minecraft_inGameHasFocus) != 0 : true;
    const bool usingItem = j.ids->EntityPlayer_isUsingItem && j.t->CallBooleanMethod(j.env, j.player, j.ids->EntityPlayer_isUsingItem) != 0;
    exc(j);
    if (!focused || screen_open(j) || gui_gui_open || caps_flag(j, f_creative) || caps_flag(j, f_flying) || usingItem) {
        Stop(&j, true, "a screen, the menu, flight or item use");
        m_drawing = Drawing{};
        return;
    }

    const bool silentMode = pi_silent.value != 0;
    if (silentMode != m_silentModeLast) {
        m_silentModeLast = silentMode;
        Stop(&j, true, "mode changed");
    }

    const P::Vec eye = eye_of(j, j.player);
    const P::Vec pos = position(j, j.player);
    const P::Vec last = prev_position(j, j.player);
    const PiRot cameraRot = camera_look(j);
    if (!P::Finite(eye) || !P::Finite(pos) || !P::Finite(last) || !sx::isfinite(cameraRot.yaw + cameraRot.pitch)) return;
    // Your last tick's movement: one tick of it ahead while aiming (the use goes out on a later tick head).
    P::Vec selfMotion = P::Sub(pos, last);
    if (P::Length(selfMotion) > 2.0) selfMotion = {};
    const bool onGround = j.t->GetBooleanField(j.env, j.player, j.ids->Entity_onGround) != 0;
    const int ping = own_ping(j);
    const double range = sx::clamp((double)pi_range.value, 8.0, 60.0);
    const int shotsSetting = sx::clamp((int)(pi_shots.value + 0.5f), 1, 3);

    // ---- this tick's pearls (and your own fresh fireballs, for Calibration) ----
    Entity captured[kCaptureLimit];
    bool complete = false;
    const int capturedCount = capture_projectiles(j, captured, complete);
    Entity pearls[kCaptureLimit];
    int pearlCount = 0;
    const bool calibrating = m_useSentMs != 0 && now - m_useSentMs < 1000 + (u64)ping;
    for (PendingUse &use : m_pendingUses) {
        // No fireball came for it: a use soon after the last one hit a server cooldown.
        if (!use.ms || now < use.ms || now - use.ms < 1000 + (u64)ping) continue;
        if (use.quick && m_shotGapMs < kShotDelayMs) {
            m_shotGapMs = kShotDelayMs;
            slinky_logf("Pearl Interceptor: a fire charge used %d ms after the last made no fireball (a server cooldown): shots now %d ms apart",
                        kShotDelayFastMs, kShotDelayMs);
        }
        use = PendingUse{};
    }
    // Your ticksExisted: the tick the pearls' ages belong to (this pass runs at the tick head, nothing ticks during it).
    const int tickBefore = j.t->GetIntField(j.env, j.player, j.ids->Entity_ticksExisted);
    const int localTick = tickBefore;
    P::BeginPass(m_tracker);
    if (++m_flightPass == 0) m_flightPass = 1;
    bool pearlSeen = false, fireballSeen = false;
    for (int ci = 0; ci < capturedCount; ++ci) {
        Entity e = captured[ci];
        const int type = e.type;
        if (type & kFireballType) {
            // Every fireball seen from its spawn is followed for the server's flight (fitted once done).
            if (e.ageKnown) {
                P::FlightTrack *track = nullptr, *free = nullptr;
                for (P::FlightTrack &t : m_flightTracks) {
                    if (t.id == e.id) { track = &t; break; }
                    if (t.id < 0 && !free) free = &t;
                }
                if (!track && free && e.state.age == 0) {
                    *free = P::FlightTrack{};
                    free->id = e.id;
                    free->start = e.state.pos;
                    free->pos = e.state.pos;
                    free->motion = e.state.motion;
                    track = free;
                }
                if (track) {
                    track->pass = m_flightPass;
                    P::ObserveFlight(*track, e.state.age, e.state.pos, e.state.motion);
                }
            }
            // Its motion at age 4..6 gives a launch speed sooner, used until the first fit.
            bool known = false;
            for (int id : m_speedIds) known = known || id == e.id;
            if (e.ageKnown && e.state.age >= 4 && e.state.age <= 6 && !known) {
                m_speedIds[m_speedNext] = e.id;
                m_speedNext = (m_speedNext + 1) % 8;
                P::NoteMeasured(m_flight.motionSpeed, P::LaunchSpeedFrom(P::kFireCharge189, P::Length(e.state.motion), e.state.age));
                if (m_flight.speed.samples == 0 && (m_speedLogged < 0.0 || sx::fabs(m_flight.motionSpeed.value - m_speedLogged) > 0.2)) {
                    m_speedLogged = m_flight.motionSpeed.value;
                    slinky_logf("Pearl Interceptor: fire charges launch at %.2f blocks per tick here, from their motion (%d sample(s); "
                                "until a flight is measured)", m_flight.motionSpeed.value, m_flight.motionSpeed.samples);
                }
            }
            if (e.id == m_trace.fireballId) {
                fireballSeen = true;
                m_trace.fireballPos = e.state.pos;
                m_trace.fireballMotion = e.state.motion;
                continue;
            }
            if (!calibrating || !e.ageKnown || e.state.age < 1 || e.state.age > 3) continue;
            bool done = false;
            for (int seen : m_calibratedIds) done = done || seen == e.id;
            if (done) continue;
            // Yours: it starts where your eye was when the use went out, along your look.
            const P::ShotModel shot = ShotNow();
            const P::Vec center{e.state.pos.x, e.state.pos.y + shot.halfHeight, e.state.pos.z};
            const P::Vec rel = P::Sub(center, m_shotEye);
            const double flat = hypot(m_shotDir.x, m_shotDir.z);
            const bool steep = flat <= 0.3;
            const double along = steep ? P::ShotDistance(shot, e.state.age + 1.0) : (rel.x * m_shotDir.x + rel.z * m_shotDir.z) / (flat * flat);
            const double dx = rel.x - m_shotDir.x * along, dz = rel.z - m_shotDir.z * along;
            if (dx * dx + dz * dz > 1.0 || along < -0.5 || along > P::ShotDistance(shot, e.state.age + 3.0) + 1.0) continue;
            const double aboveEye = rel.y - m_shotDir.y * along;
            const bool used = !steep && P::NoteSpawn(m_calibration, aboveEye, shot.centerAboveEye);
            m_calibratedIds[m_calibratedNext] = e.id;
            m_calibratedNext = (m_calibratedNext + 1) % 4;
            // The delay to the server, measured (the median of the last few): of the uses still waiting, the one it fits.
            PendingUse *owner = nullptr;
            double delay = -1.0;
            for (PendingUse &use : m_pendingUses) {
                if (!use.ms || now < use.ms) continue;
                const double d = (double)(now - use.ms) - 50.0 * e.state.age;
                if (d < 0.0 || d > 1500.0) continue;
                if (!owner || (m_delaySamples > 0 ? sx::fabs(d - m_delayMs) < sx::fabs(delay - m_delayMs) : use.ms < owner->ms)) {
                    owner = &use;
                    delay = d;
                }
            }
            const int useTick = owner ? owner->tick : -1;
            if (owner) *owner = PendingUse{};
            if (delay >= 0.0 && delay <= 1500.0) {
                m_delayRing[m_delayNext] = delay;
                m_delayNext = (m_delayNext + 1) % 5;
                ++m_delaySamples;
                const int n = sx::min(m_delaySamples, 5);
                double sorted[5];
                for (int i = 0; i < n; ++i) {
                    double v = m_delayRing[i];
                    int k = i;
                    for (; k > 0 && sorted[k - 1] > v; --k) sorted[k] = sorted[k - 1];
                    sorted[k] = v;
                }
                m_delayMs = n % 2 ? sorted[n / 2] : 0.5 * (sorted[n / 2 - 1] + sorted[n / 2]);
            }
            // The lead in ticks: the pearl steps a shot used at the head of tick T meets, counted on your own ticks.
            if (useTick >= 0 && tickBefore > 0) {
                const int lead = (tickBefore - e.state.age) - useTick;
                if (lead >= 0 && lead <= P::kMaxOffsetTicks) {
                    m_leadRing[m_leadNext] = lead;
                    m_leadNext = (m_leadNext + 1) % 5;
                    ++m_leadSamples;
                    const int n = sx::min(m_leadSamples, 5);
                    int sorted[5];
                    for (int i = 0; i < n; ++i) {
                        int v = m_leadRing[i];
                        int k = i;
                        for (; k > 0 && sorted[k - 1] > v; --k) sorted[k] = sorted[k - 1];
                        sorted[k] = v;
                    }
                    m_leadTicks = sorted[n / 2];
                }
            }
            if (m_trace.pearlId >= 0 && m_trace.fireballId < 0) {
                m_trace.fireballId = e.id;
                fireballSeen = true;
                m_trace.fireballPos = e.state.pos;
                m_trace.fireballMotion = e.state.motion;
            }
            slinky_logf("Pearl Interceptor: your fireball started %.2f blocks above your eye (%s; offset %+.2f after %d sample(s)); "
                        "use to fireball %.0f ms (median %.0f ms), lead %d ticks (%d sample(s))", aboveEye,
                        steep ? "steep look, not used" : (used ? "used" : "left out, too far off"), m_calibration.offset, m_calibration.samples,
                        delay, m_delayMs, LeadTicks(ping), m_leadSamples);
            continue;
        }
        if ((type & kPearlType) == 0) continue;
        if (e.id == m_trace.pearlId) {
            pearlSeen = true;
            m_trace.pearlPos = e.state.pos;
        }
        if (pearlCount >= kCaptureLimit) continue;
        if (P::Length(e.state.motion) < kMinPearlSpeed || P::Length(P::Sub(e.state.pos, eye)) > P::kEngageRange) continue;
        bool firstSight = false;
        const char *skipReason = nullptr;
        P::Seen *seen = P::Observe(m_tracker, e.id, [&] {
            firstSight = true;
            const P::Thrower who = ThrowerOf(j, e, eye);
            if (who == P::Thrower::Self || who == P::Thrower::Ally) {
                skipReason = who == P::Thrower::Self ? "yours" : "thrown by a friend, teammate or bot";
                return true;
            }
            if (who == P::Thrower::Unknown) {
                skipReason = "thrower unknown, close to you: taken as yours";
                if (P::Length(P::Sub(e.state.pos, eye)) < P::kOwnRadius) return true;
                skipReason = "thrower unknown, already flying when Pearl Interceptor started watching";
                if (now - m_watchSinceMs < kWatchGraceMs) return true;
                skipReason = "thrower unknown, first seen too late in its flight";
                if (!e.ageKnown || e.state.age > P::kFreshPearlTicks) return true;
            }
            return false;
        });
        if (!seen) continue;
        if (firstSight) {
            seen->firstMs = now;
            if (seen->skip && skipReason)
                slinky_logf("Pearl Interceptor: pearl %d left alone (%s, %.1f blocks away)", e.id, skipReason, P::Length(P::Sub(e.state.pos, eye)));
        }
        if (seen->skip || seen->shots >= shotsSetting) continue;
        if (!e.ageKnown) e.state.age = (int)((now - seen->firstMs) / 50);
        if (firstSight && e.ageKnown && e.state.age == 0) {
            seen->launch = P::LaunchFromFirstSight(P::kPearl189, e.state);
            seen->launchKnown = true;
        }
        if (seen->launchKnown && e.ageKnown && e.state.age >= 0) {
            // The server's pearl, not the client's copy a move behind it.
            const double moves = (double)(e.state.age - seen->launch.age);
            const P::Vec copy = P::PearlAt(P::kPearl189, seen->launch, moves - 1.0);
            if (e.state.age < 10 && P::Length(P::Sub(copy, e.state.pos)) > P::kLaunchMismatch) seen->launchKnown = false;
            else e.state = P::ServerPearlAt(P::kPearl189, seen->launch, e.state.age);
        }
        pearls[pearlCount++] = e;
    }
    // A failed capture expires nothing: a pearl it missed keeps its shots and its thrower.
    if (complete) {
        P::EndPass(m_tracker);
        TraceOutcome(now, pearlSeen, fireballSeen);
        for (P::FlightTrack &t : m_flightTracks) {
            if (t.id < 0 || (t.pass == m_flightPass && !P::FlightDone(t))) continue;
            NoteFlight(t);
            t = P::FlightTrack{};
        }
    }

    // ---- target: the newest pearl coming toward you, else the newest ----
    int pick = -1;
    bool pickIncoming = false;
    for (int i = 0; i < pearlCount; ++i) {
        const bool incoming = P::Incoming(eye, pearls[i].state);
        if (pi_only_incoming.value && !incoming) continue;
        if (pick < 0 || (incoming && !pickIncoming) || (incoming == pickIncoming && pearls[i].state.age < pearls[pick].state.age)) {
            pick = i;
            pickIncoming = incoming;
        }
    }
    if (pick < 0) {
        FlushNote();
        Stop(&j, true, "no pearl to shoot");
        m_drawing = Drawing{};
        return;
    }
    const Entity &pearl = pearls[pick];
    if (pearl.id != m_noteId) {
        FlushNote();
        m_noteId = pearl.id;
    }
    if (pearl.id != m_targetId) {
        m_targetId = pearl.id;
        m_noSolutionSinceMs = 0;
    }

    // ---- where it lands (traced step by step; again when it left the traced path) ----
    {
        const int since = pearl.state.age - m_landing.origin.age;
        const bool retrace = m_landing.id != pearl.id || since < 0 || now - m_landing.tracedMs > kRetraceMs ||
                             P::Length(P::Sub(P::PearlAt(P::kPearl189, m_landing.origin, since), pearl.state.pos)) > kRetraceDeviation;
        if (retrace) {
            int steps = P::kMaxPearlSteps;
            bool intoVoid = false;
            for (int n = 0; n < P::kMaxPearlSteps; ++n) {
                const P::Vec a = P::PearlAt(P::kPearl189, pearl.state, n);
                const P::Vec b = P::PearlAt(P::kPearl189, pearl.state, n + 1.0);
                if (b.y < -64.0) { steps = n; intoVoid = true; break; }
                if (TraceBlocks(j, a, b)) { steps = n; break; }
            }
            // Where the void starts before the landing: the latest point of the path with nothing below it.
            int voidAge = -1;
            if (!intoVoid && steps < P::kMaxPearlSteps)
                for (int k = steps - 1; k >= 0; --k) {
                    const P::Vec at = P::PearlAt(P::kPearl189, pearl.state, k);
                    if (!TraceBlocks(j, at, P::Vec{at.x, -1.0, at.z})) { voidAge = pearl.state.age + k; break; }
                }
            Landing l{};
            l.id = pearl.id;
            l.origin = pearl.state;
            l.landAge = pearl.state.age + steps;
            l.tracedMs = now;
            l.intoVoid = intoVoid;
            l.voidAge = voidAge;
            m_landing = l;
        }
    }
    const int landSteps = sx::max(0, m_landing.landAge - pearl.state.age);
    if (m_landing.intoVoid) {
        Note("it falls into the void anyway", pearl.state.age, landSteps, ping);
        if (m_phase != Phase::Idle && m_phase != Phase::Fire) Stop(&j, true, "the pearl falls into the void anyway");
        m_drawing = Drawing{};
        return;
    }

    // ---- the aim ----
    P::Problem problem{};
    problem.pearl = P::kPearl189;
    problem.state = pearl.state;
    problem.landSteps = landSteps;
    problem.shot = ShotNow();
    problem.centerOffset = m_calibration.offset;
    problem.youngLead = pearl.state.age < P::kYoungPearlTicks;
    problem.maxRange = range;
    const int lead = LeadTicks(ping);
    // Aiming: the use goes out a tick from now at the earliest, from where you will be then.
    P::Problem planned = problem;
    planned.offset = lead + 1;
    planned.shooter = P::Shooter{P::Add(eye, selfMotion), selfMotion, onGround};
    // Firing: the server uses the item at the position of your last movement packet.
    P::Problem firing = problem;
    firing.offset = lead;
    firing.shooter = P::Shooter{eye, selfMotion, onGround};

    const P::Seen *tracked = P::Find(m_tracker, pearl.id);
    const int shotsMade = tracked ? tracked->shots : 0;
    const int shotsLeft = sx::max(1, shotsSetting - shotsMade);
    const double gapTicks = sx::ceil(m_shotGapMs / 50.0) + 1.0;
    const float yawRef = m_haveLook ? m_look.yaw : cameraRot.yaw;
    P::MeetTiming meet{};
    P::Solution aimed{};
    bool clear = false;
    bool overVoid = false;
    if (m_phase != Phase::Idle && m_meet.pearlId == pearl.id && m_meet.shots == shotsMade) {
        meet = P::MeetAt(planned, m_meet.age - pearl.state.age, false);
        if (meet.ok && (meet.reach < P::kMinInterceptDistance - 1.0 || meet.reach > planned.maxRange)) meet = P::MeetTiming{};
        if (meet.ok) {
            aimed = P::SolveMeeting(planned, meet, yawRef);
            clear = aimed.ok && !TraceBlocks(j, aimed.start, aimed.aimPoint);
        }
    }
    if (!meet.ok || !clear) {
        const double minSlack = m_phase == Phase::Idle ? kPrepSlackTicks : kTurnSlackTicks;
        const double reserve = (shotsLeft - 1) * gapTicks;
        auto pickMeet = [&](double cap, bool needVoid) {
            for (int attempt = 0; attempt < kPickAttempts; ++attempt) {
                meet = P::PickMeeting(planned, cap, minSlack, reserve);
                clear = false;
                if (!meet.ok) return;
                cap = meet.meetStep - 1.0;
                if (needVoid && TraceBlocks(j, meet.point, P::Vec{meet.point.x, -1.0, meet.point.z})) {
                    meet = P::MeetTiming{};
                    continue;
                }
                aimed = P::SolveMeeting(planned, meet, yawRef);
                clear = aimed.ok && !TraceBlocks(j, aimed.start, aimed.aimPoint);
                if (clear) {
                    overVoid = needVoid;
                    return;
                }
            }
        };
        if (m_landing.voidAge >= 0) pickMeet((double)(m_landing.voidAge - pearl.state.age), true);
        if (meet.ok && clear && aimed.score.robust < 0.0) {
            // Over the void but not a hit a tick early or late: the later one short of the landing when it holds up better.
            const P::MeetTiming voidMeet = meet;
            const P::Solution voidAim = aimed;
            const bool voidOver = overVoid;
            pickMeet(P::LastShortStep(planned, P::kShortOfLandingBlocks), false);
            if (!(meet.ok && clear && aimed.score.robust > voidAim.score.robust)) {
                meet = voidMeet;
                aimed = voidAim;
                clear = true;
                overVoid = voidOver;
            }
        } else if (!meet.ok || !clear)
            pickMeet(P::LastShortStep(planned, P::kShortOfLandingBlocks), false);
        if (meet.ok) m_meet = Meeting{pearl.id, shotsMade, pearl.state.age + meet.meetStep};
    }
    const P::Solution *chosen = meet.ok && clear ? &aimed : nullptr;
    const P::MeetTiming useNow = meet.ok ? P::MeetAt(firing, meet.meetStep, false) : P::MeetTiming{};
    const bool tooLate = !useNow.ok || useNow.slack < -kLateSlackTicks;
    const bool tooEarly = meet.ok && meet.slack > kEngageSlackTicks;

    if (pi_render.value) {
        Drawing drawing{};
        drawing.valid = true;
        drawing.atMs = now;
        const int lastStep = sx::min(landSteps, P::kMaxPearlSteps);
        const int points = sx::min(kDrawPoints, lastStep + 1);
        for (int i = 0; i < points; ++i) {
            const double n = points > 1 ? (double)lastStep * i / (points - 1) : 0.0;
            drawing.path[i] = P::PearlAt(P::kPearl189, pearl.state, n);
        }
        drawing.pathCount = points;
        if (chosen) {
            drawing.haveShot = true;
            drawing.shotStart = chosen->start;
            drawing.aimPoint = chosen->aimPoint;
        }
        m_drawing = drawing;
    }

    if (tooLate && m_phase != Phase::Fire) {
        if (m_phase != Phase::Idle) {
            const P::Seen *shot = P::Find(m_tracker, pearl.id);
            if (shot && shot->shots > 0) Stop(&j, true, "shot made; no later meeting for another");
            else StopLate(&j, now, useNow);
        } else
            Note(meet.ok ? "too late for its meeting" : "no meeting a fire charge can make in time (4 blocks to Range, short of its landing)",
                 pearl.state.age, landSteps, ping);
        return;
    }
    if (tooEarly && m_phase == Phase::Idle) return;   // not yet: the use is not due for a while
    if (!chosen) {
        if (m_phase == Phase::Idle) {
            char why[160];
            libc_snprintf(why, sizeof why, "no clear shot (%s; meeting %.1f blocks away at its age %.1f, fireball flight %.1f ticks)",
                          !meet.ok ? "no meeting" : (aimed.ok ? "the way is blocked" : "no look crosses the fireball"), meet.reach,
                          pearl.state.age + meet.meetStep, meet.flightTicks);
            Note(why, pearl.state.age, landSteps, ping);
            return;
        }
        if (!m_noSolutionSinceMs) m_noSolutionSinceMs = now;
        if (now - m_noSolutionSinceMs > kNoSolutionGraceMs) Stop(&j, true, "no clear shot at the pearl");
        return;
    }
    m_noSolutionSinceMs = 0;

    // ---- the fire charge ----
    if (m_phase == Phase::Idle || now - m_hotbarReadMs >= kHotbarReadMs) {
        m_hotbarReadMs = now;
        // Hotbar slot holding a fire charge (the held slot first), or -1.
        const int held = current_slot(j);
        int found = -1;
        for (int i = 0; i < 9; i++) {
            jobject st = stack_in_slot(j, i);
            const bool charge = is_fire_charge(j, st);
            del(j, st);
            if (!charge) continue;
            if (i == held) { found = i; break; }
            if (found < 0) found = i;
        }
        m_fireSlot = found;
    }
    if (m_fireSlot < 0) {
        if (m_noChargeNoticeMs == 0 || now - m_noChargeNoticeMs > kNoChargeNoticeMs) {
            m_noChargeNoticeMs = now;
            slinky_notify("Pearl Interceptor: no fire charge in your hotbar");
        }
        Stop(&j, true, "no fire charge in the hotbar");
        return;
    }
    const int current = current_slot(j);
    if (current < 0) return;
    if (current != m_fireSlot && !kAutoSwitch) {
        Stop(&j, true, "the fire charge is not held (Auto switch is off)");
        return;
    }

    if (m_phase == Phase::Idle) {
        // A new engagement: take the mode and start from where the camera is.
        m_noteEngaged = true;
        m_phase = Phase::Aim;
        m_phaseSinceMs = now;
        m_engagedMs = now;
        m_waitReason = "the look";
        m_lastSentDepth = -1e9;
        m_silent = silentMode;
        m_look = L::Look{cameraRot.yaw, cameraRot.pitch};
        m_haveLook = true;
        m_savedSlot = current;
        if (m_restoreSlot >= 0 && current == m_restoreFrom) m_savedSlot = m_restoreSlot;   // a switch back still waiting
        m_restoreSlot = m_restoreFrom = -1;
        m_expectedSlot = current;
        m_slotReadyMs = current == m_fireSlot ? now : 0;
        m_switchQueuedMs = 0;
        m_useKeyHeld = true;   // while the fire charge is ours, a held right click must not use extra charges
        const P::Vec land = P::PearlAt(P::kPearl189, pearl.state, landSteps);
        slinky_logf("Pearl Interceptor: pearl %d (%s, age %d, lands in %d ticks), aim %.1f/%.1f at a meeting %.1f blocks away at its age %.1f, "
                    "%.1f blocks short of its landing%s (fireball flight %.1f ticks, use in %.1f ticks, depth %.2f, worst %.2f), "
                    "lead %d ticks (%s %.0f ms), shot %d of %d", pearl.id, pickIncoming ? "incoming" : "passing", pearl.state.age, landSteps,
                    chosen->look.yaw, chosen->look.pitch, meet.reach, pearl.state.age + meet.meetStep,
                    hypot(meet.point.x - land.x, meet.point.z - land.z), overVoid ? ", over the void" : "", meet.flightTicks, meet.slack,
                    chosen->score.nominal, chosen->score.robust, lead, m_delaySamples > 0 ? "measured" : "tab ping",
                    m_delaySamples > 0 ? m_delayMs : (double)ping, shotsMade + 1, shotsSetting);
    }

    // ---- the look ----
    bool owned = update_rotation_priority_peak(PI_PRIORITY);   // another module's higher look (Clutch, Auto Aim...) holds it
    if (owned && m_silent) {
        if (m_phase != Phase::Fire) m_look = chosen->look;
        const PiRot put = put_look(j, m_look.yaw, m_look.pitch);   // on the mouse grid, in the sent look's frame
        m_look = L::Look{put.yaw, put.pitch};
        s_rotating = true;
        m_silentPublished = true;
    } else if (owned) {
        // Normal mode: the camera turns, kNormalTurnPerPass per Stitch pass (three passes a tick).
        if (m_phase != Phase::Fire) {
            L::Look at{cameraRot.yaw, cameraRot.pitch};
            for (int k = 0; k < kPassesPerTick; ++k) at = L::Step(at, chosen->look, kNormalTurnPerPass);
            m_look = at;
        }
        set_entity_rotation(j.jvm, j.player, PiRot{m_look.yaw, m_look.pitch});
        exc(j);
        m_visiblePublished = true;
    }
    if (!owned) {
        m_waitReason = "the look is another module's";
        if (!m_notWinnerSinceMs) m_notWinnerSinceMs = now;
        else if (now - m_notWinnerSinceMs > kNotWinnerLimitMs) Stop(&j, true, "another module holds the look");
        return;
    }
    m_notWinnerSinceMs = 0;

    // ---- the slot ----
    if (current != m_fireSlot) {
        if (current != m_expectedSlot) {
            // The player picked a slot: it is theirs, no switch back.
            m_savedSlot = -1;
            Stop(&j, true, "you changed slots");
            return;
        }
        m_waitReason = "the slot switch";
        if (!m_switchQueuedMs) {
            if (m_slotWriteTick != m_tick) {
                m_slotWriteTick = m_tick;
                set_slot(j, m_fireSlot);
                m_switchQueuedMs = now;
                m_expectedSlot = m_fireSlot;   // applied on this thread at once; the next pass sees it held
            }
        } else if (now - m_switchQueuedMs > kSwitchTimeoutMs) {
            Stop(&j, true, "the slot switch did not apply");
        }
        return;
    }
    m_expectedSlot = m_fireSlot;
    if (!m_slotReadyMs) m_slotReadyMs = now;

    // ---- the shot ----
    P::Seen *seen = P::Find(m_tracker, pearl.id);
    if (!seen) return;
    if (m_phase == Phase::Fire) return;
    const u64 shotDelay = (u64)m_shotGapMs;
    if (now - m_slotReadyMs < kSlotSettleMs || (m_shotAtMs && now - m_shotAtMs < shotDelay) || (seen->lastShotMs && now - seen->lastShotMs < shotDelay)) {
        m_waitReason = now - m_slotReadyMs < kSlotSettleMs ? "the slot settle" : "the wait between shots";
        return;
    }
    // A switch made this pass reaches the server with the use (sendUseItem syncs the slot first), but Stitch lets the
    // switch apply on one pass and uses on a later one.
    if (m_switchQueuedMs == now) return;

    // The server launches along the look it already has: the last movement packet's.
    if (!s_sent_have || (m_silent && !s_sent_silent)) {
        m_waitReason = "a movement packet with the look";
        return;
    }
    const L::Look sentLook{s_sent_yaw, s_sent_pitch};
    // On time: a use at this tick head puts the fireball at the meeting point when the pearl gets there.
    const P::MeetTiming &fireTiming = useNow;
    if (!fireTiming.ok || fireTiming.slack > kFireSlackTicks) {
        m_waitReason = "the use to come due";
        return;
    }
    if (fireTiming.slack < -kLateSlackTicks) {
        StopLate(&j, now, fireTiming);
        return;
    }
    P::Score score{};
    if (!P::LookHits(firing, sentLook, score)) {
        m_waitReason = "a sent look that hits";
        m_lastSentDepth = score.nominal;
        return;
    }

    // HealItemUse at the tick head: the vanilla right click in air (C09 sync, then C08 with the stack).
    jobject held = stack_in_slot(j, m_fireSlot);
    if (!is_fire_charge(j, held)) {
        del(j, held);
        Stop(&j, true, "no fire charge in the hotbar");
        return;
    }
    jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
    if (exc(j)) pc = 0;
    bool applied = false;
    if (pc) {
        j.t->CallBooleanMethod(j.env, pc, m_use_item, j.player, j.world, held);
        applied = !exc(j);
    }
    del(j, pc);
    del(j, held);
    m_phase = Phase::Fire;
    m_phaseSinceMs = now;
    m_firedId = pearl.id;
    m_shotEye = eye;
    m_shotDir = P::DirectionOf(sentLook);
    if (m_trace.pearlId != pearl.id) {
        m_trace = ShotTrace{};
        m_trace.pearlId = pearl.id;
        m_trace.point = fireTiming.point;
        m_trace.landing = P::PearlAt(P::kPearl189, pearl.state, landSteps);
        m_trace.pearlPos = pearl.state.pos;
        m_trace.firedMs = now;
        m_trace.slack = fireTiming.slack;
    }
    if (applied) SettleShot(now, localTick);
    else m_phase = Phase::Aim;
}

// ============================================================================================================
// handlers
// ============================================================================================================
// slot 0: the tick head - Update
extern "C" void pearl_interceptor_on_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    const bool was = s_rotated_last;
    J j;
    if (!begin(j, ctx, 384)) { s_rotated_last = s_rotating = s_returning = false; return; }
    s_in_update = true;
    if (pearl_interceptor_module.enabled == 1) s_ap.Update(j);
    else s_rotating = false;
    s_in_update = false;
    if (s_rotating) s_returning = false;
    else if (was || s_returning) {
        // the silent look ended: walk back to the camera over a few ticks (Stitch), not in one packet
        s_returning = in_world(j) && walk_back(j);
        if (s_returning) s_rotating = true;
    }
    s_rotated_last = s_rotating;
    end(j);
}

// slot 13: keep the engine's silent look on while ours is set this tick
extern "C" void pearl_interceptor_rotation_flag(void *event) {
    if (s_rotating && event) *(unsigned short *)((char *)event + 8) = 0x101;
}

// slot 14: rightClickMouse - the use key is released while the fire charge is ours
struct PiClick { int type; int padding_04; Ctx *ctx; unsigned char flag, cancel; };
extern "C" void pearl_interceptor_on_right_click(void *event) {
    PiClick *e = (PiClick *)event;
    if (!e || e->flag != 0 || pearl_interceptor_module.enabled != 1) return;
    if (s_ap.m_useKeyHeld && s_ap.m_phase != Phase::Idle) e->cancel = 1;
}

// slot 23: outbound C03 with a rotation - the look the server has (SentRotationLedger)
struct PiSend { long long type; Jvm *jvm; void *net; void *pkt; unsigned char cancel; };
extern "C" void pearl_interceptor_on_packet_send(void *event) {
    PiSend *e = (PiSend *)event;
    if (!e || !e->jvm || !e->pkt || !s_ok) return;
    Jvm *jvm = e->jvm;
    if (!jvm->ids || !jvm->env || jvm->ids->variant == 0) return;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (!t) return;
    jobject p = (jobject)e->pkt;
    if (!t->IsInstanceOf(env, p, jvm->ids->C03PacketPlayer)) return;
    if (t->GetBooleanField(env, p, f_c03_rotating)) {
        s_sent_yaw = t->GetFloatField(env, p, f_c03_yaw);
        s_sent_pitch = t->GetFloatField(env, p, f_c03_pitch);
        s_sent_silent = s_rotating ? 1 : 0;
        s_sent_have = 1;
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
}

// slot 5: OnEnable / OnDisable
struct PiToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
extern "C" void pearl_interceptor_on_toggle(void *event) {
    PiToggle *e = (PiToggle *)event;
    if (!e || e->desc != (void *)&pearl_interceptor_module) return;
    J j;
    const bool began = begin(j, e->ctx, 64);
    const bool ok = began && in_world(j);
    J *jp = ok ? &j : nullptr;
    if (e->on) {
        s_ap.ResetState();
        s_ap.m_watchSinceMs = now_ms();
    } else {
        // A switch back still waiting for its tick has no later pass: do it now.
        if (jp && s_ap.m_restoreSlot >= 0 && current_slot(j) == s_ap.m_restoreFrom) s_ap.QueueSlotBack(j, s_ap.m_restoreSlot, s_ap.m_restoreFrom, true);
        s_ap.m_restoreSlot = s_ap.m_restoreFrom = -1;
        s_ap.Stop(jp, true, "turned off", true);
        s_ap.ResetState();
        if (jp && s_rotated_last) release_look(j);
        s_rotated_last = s_rotating = s_returning = false;
    }
    if (began) end(j);
}

// slot 26: unload - the slot goes back and the look is released like a disable
extern "C" void pearl_interceptor_on_shutdown(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    const bool began = begin(j, ctx, 32);
    J *jp = began && in_world(j) ? &j : nullptr;
    if (jp && s_ap.m_restoreSlot >= 0) s_ap.QueueSlotBack(j, s_ap.m_restoreSlot, s_ap.m_restoreFrom, true);
    s_ap.m_restoreSlot = s_ap.m_restoreFrom = -1;
    s_ap.Stop(jp, true, "unloading", true);
    s_ap.ResetState();
    if (jp && s_rotated_last) release_look(j);   // a walk-back still running
    if (began) {
        if (s_ap.m_worldWeak) j.t->DeleteWeakGlobalRef(j.env, s_ap.m_worldWeak);
        end(j);
    }
    s_ap.m_worldWeak = 0;
    s_rotated_last = s_rotating = s_returning = false;
}

// ------------------------------------------------------------------------------------------------------------
// RenderOverlay: the pearl's predicted path (accent) and the fireball's planned line with the aim point (orange)
// ------------------------------------------------------------------------------------------------------------
struct PiRender { long long type; double camx, camy, camz; Ctx *ctx; float partial; };
static float s_lines[3 * 128];
static int s_line_n;
static void line(const PiRender *h, const P::Vec &a, const P::Vec &b) {
    if (s_line_n + 2 > 128) return;
    float *o = s_lines + 3 * s_line_n;
    o[0] = (float)(a.x - h->camx); o[1] = (float)(a.y - h->camy); o[2] = (float)(a.z - h->camz);
    o[3] = (float)(b.x - h->camx); o[4] = (float)(b.y - h->camy); o[5] = (float)(b.z - h->camz);
    s_line_n += 2;
}
static void flush(float width, float r, float g, float b, float a) {
    if (!s_line_n) return;
    (*ptr_to_pGlLineWidth)(width);
    (*ptr_to_pGlColor4f)(r, g, b, a);
    (*ptr_to_pGlEnableClientState)(0x8074);   // GL_VERTEX_ARRAY
    (*ptr_to_pGlVertexPointer)(3, 0x1406, 0, s_lines);
    (*ptr_to_pGlDrawArrays)(1, 0, s_line_n);  // GL_LINES
    s_line_n = 0;
}
extern "C" void pearl_interceptor_on_render_world(void *event) {
    PiRender *h = (PiRender *)event;
    if (!h || !h->ctx || !h->ctx->world || !h->ctx->player || pearl_interceptor_module.enabled != 1 || !pi_render.value) return;
    const Drawing &d = s_ap.m_drawing;
    if (!d.valid || now_ms() - d.atMs > 250 || d.pathCount < 2) return;
    (*ptr_to_pGlEnable)(0xbe2);   // GL_BLEND
    s_line_n = 0;
    for (int i = 1; i < d.pathCount; ++i) line(h, d.path[i - 1], d.path[i]);
    flush(1.5f, 0x48 / 255.0f, 0xE5 / 255.0f, 1.0f, 0.95f);
    if (d.haveShot) {
        line(h, d.shotStart, d.aimPoint);
        const P::Vec &p = d.aimPoint;
        const double s = 0.25;
        line(h, P::Vec{p.x - s, p.y, p.z}, P::Vec{p.x + s, p.y, p.z});
        line(h, P::Vec{p.x, p.y - s, p.z}, P::Vec{p.x, p.y + s, p.z});
        line(h, P::Vec{p.x, p.y, p.z - s}, P::Vec{p.x, p.y, p.z + s});
        flush(1.5f, 1.0f, 140 / 255.0f, 40 / 255.0f, 0.92f);
    }
    disable_vertex_array_state();
}
