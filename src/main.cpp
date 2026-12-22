// Frame Counter & Frame Windows - a Geode mod for Geometry Dash 2.2081
//
// 1. Frame counter: tick / rendered frames / time / death tick in a corner.
// 2. Frame windows: record a run, analyze it, then replay it with a circle at
//    every click/release showing how many 240 Hz ticks you could have pressed
//    on and still survived, plus a side counter colored purple (easy) to
//    red (1 frame).
//
// How the analysis works:
//   The recorded run is replayed tick by tick in practice mode. Shortly before
//   each input a practice checkpoint is taken. From that checkpoint the input
//   is re-simulated moved 1, 2, 3... ticks earlier and later (a press moves
//   together with its release) until the player dies within the "survive
//   ticks" window. window = earliest-ok + latest-ok + 1.

#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GameStatsManager.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

namespace {
    // The 240 Hz tick that is about to be processed.
    int currentTick(PlayLayer* pl) {
        return static_cast<int>(std::floor(pl->m_gameState.m_levelTime * 240.0 + 0.25)) + 1;
    }

    ccColor3B hueColor(float hueDeg) {
        float h = std::fmod(hueDeg, 360.f);
        if (h < 0.f) h += 360.f;
        h /= 60.f;
        int i = static_cast<int>(h);
        float f = h - static_cast<float>(i);
        float q = 1.f - f;
        float r = 0.f, g = 0.f, b = 0.f;
        switch (i) {
            case 0: r = 1.f; g = f;   b = 0.f; break;
            case 1: r = q;   g = 1.f; b = 0.f; break;
            case 2: r = 0.f; g = 1.f; b = f;   break;
            case 3: r = 0.f; g = q;   b = 1.f; break;
            case 4: r = f;   g = 0.f; b = 1.f; break;
            default: r = 1.f; g = 0.f; b = q;  break;
        }
        ccColor3B c;
        c.r = static_cast<GLubyte>(r * 255.f);
        c.g = static_cast<GLubyte>(g * 255.f);
        c.b = static_cast<GLubyte>(b * 255.f);
        return c;
    }

    // 1 tick = red, maxRange ticks or more = purple
    ccColor3B windowColor(float window, int maxRange) {
        int m = std::max(2, maxRange);
        float t = std::clamp((window - 1.f) / static_cast<float>(m - 1), 0.f, 1.f);
        return hueColor(280.f * t);
    }

    ccColor4F toColor4F(ccColor3B c, float a) {
        ccColor4F out;
        out.r = c.r / 255.f;
        out.g = c.g / 255.f;
        out.b = c.b / 255.f;
        out.a = a;
        return out;
    }
}

// ---------------------------------------------------------------------------
// settings
// ---------------------------------------------------------------------------

struct Config {
    // counter
    bool enabled = true;
    bool showTicks = true;
    bool showFrames = false;
    bool showTime = false;
    bool showDeath = true;
    bool practiceOnly = false;
    bool singleLine = false;
    std::string position = "Bottom Left";
    std::string font = "Big Font";
    float scale = 0.4f;
    GLubyte opacity = 180;
    ccColor3B color = {255, 255, 255};

    // frame window analysis
    bool ultra = false;
    int minRange = 1;
    int maxRange = 12;
    int maxSurvive = 240;
    int grace = 0;
    bool analyzeReleases = true;
    int budgetMs = 50;

    // circles
    bool replayOnly = true;
    bool showCircles = true;
    bool circlesAlways = false;
    bool labelsBeside = true;
    bool showPresses = true;
    bool showReleases = true;
    bool showUnknown = true;
    bool showCapped = false;
    float circleSize = 7.f;
    float circleLabelScale = 0.35f;

    // tally counter / last timing / ding
    bool showCounter = true;
    std::string buckets = "1,2,3,4,5,6,8,10,12,15,20";
    bool counterRight = false;
    float counterScale = 0.45f;
    bool showTotal = true;
    bool showLast = false;
    float lastScale = 0.8f;
    bool ding = true;
    float dingVolume = 0.6f;

    std::string overlaySignature() const {
        char buf[256];
        std::snprintf(
            buf, sizeof(buf), "%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%.3f|%.3f",
            ultra, minRange, maxRange, showCircles, circlesAlways, labelsBeside, showPresses,
            showReleases, showUnknown, showCapped, circleSize, circleLabelScale
        );
        return buf;
    }

    std::string counterSignature() const {
        char buf[256];
        std::snprintf(
            buf, sizeof(buf), "%d|%d|%d|%d|%d|%d|%d|%.3f|%s",
            ultra, minRange, maxRange, showPresses, showReleases, counterRight, showTotal,
            counterScale, buckets.c_str()
        );
        return buf;
    }
};

// Set when the running mod.json doesn't have a setting this code expects
// (happens if main.cpp was updated but mod.json wasn't).
static bool g_settingsOutdated = false;

template <class T>
static T settingOr(char const* key, T fallback) {
    auto mod = Mod::get();
    if (!mod->hasSetting(key)) {
        g_settingsOutdated = true;
        return fallback;
    }
    return mod->getSettingValue<T>(key);
}

static Config readConfig() {
    Config c;
    c.enabled      = settingOr<bool>("enabled", true);
    c.showTicks    = settingOr<bool>("show-ticks", true);
    c.showFrames   = settingOr<bool>("show-frames", false);
    c.showTime     = settingOr<bool>("show-time", false);
    c.showDeath    = settingOr<bool>("show-death", true);
    c.practiceOnly = settingOr<bool>("practice-only", false);
    c.singleLine   = settingOr<bool>("single-line", false);
    c.position     = settingOr<std::string>("position", std::string("Bottom Left"));
    c.font         = settingOr<std::string>("font", std::string("Big Font"));
    c.scale        = static_cast<float>(settingOr<double>("scale", 0.4));
    c.opacity      = static_cast<GLubyte>(
        std::clamp<int64_t>(settingOr<int64_t>("opacity", int64_t(180)), 0, 255)
    );
    c.color        = settingOr<ccColor3B>("color", ccColor3B{255, 255, 255});

    c.ultra           = settingOr<bool>("ultra", false);
    c.minRange        = static_cast<int>(settingOr<int64_t>("fw-min", int64_t(1)));
    c.maxRange        = static_cast<int>(settingOr<int64_t>("max-frames", int64_t(12)));
    if (c.maxRange < c.minRange) std::swap(c.minRange, c.maxRange);
    c.maxSurvive      = static_cast<int>(settingOr<int64_t>("fw-max-survive", int64_t(240)));
    c.grace           = static_cast<int>(settingOr<int64_t>("fw-after-next", int64_t(0)));
    c.analyzeReleases = settingOr<bool>("fw-analyze-releases", true);
    c.budgetMs        = static_cast<int>(settingOr<int64_t>("fw-speed", int64_t(50)));

    c.replayOnly      = settingOr<bool>("fw-replay-only", true);
    c.showCircles     = settingOr<bool>("fw-show-circles", true);
    c.circlesAlways   = settingOr<std::string>("fw-circles-mode", std::string("Appear as you pass")) == "Always";
    c.labelsBeside    = settingOr<std::string>("fw-label-position", std::string("Left / Right")) != "Above / Below";
    c.showPresses     = settingOr<bool>("fw-show-presses", true);
    c.showReleases    = settingOr<bool>("fw-show-releases", true);
    c.showUnknown     = settingOr<bool>("fw-show-unknown", true);
    c.showCapped      = settingOr<bool>("fw-show-capped", false);
    c.circleSize      = static_cast<float>(settingOr<double>("fw-circle-size", 7.0));
    c.circleLabelScale = static_cast<float>(settingOr<double>("fw-label-scale", 0.35));

    c.showCounter     = settingOr<bool>("fw-show-counter", true);
    c.buckets         = settingOr<std::string>("fw-buckets", std::string("1,2,3,4,5,6,8,10,12,15,20"));
    c.counterRight    = settingOr<std::string>("fw-counter-side", std::string("Left")) == "Right";
    c.counterScale    = static_cast<float>(settingOr<double>("fw-counter-scale", 0.45));
    c.showTotal       = settingOr<bool>("fw-show-total", true);
    c.showLast        = settingOr<bool>("fw-show-last", false);
    c.lastScale       = static_cast<float>(settingOr<double>("fw-last-scale", 0.8));
    c.ding            = settingOr<bool>("fw-ding", true);
    c.dingVolume      = static_cast<float>(settingOr<double>("fw-ding-volume", 0.6));
    return c;
}

// "1,2,4,8" -> {1-1, 2-2, 3-4, 5-8}, clipped to [minRange, maxRange]
static std::vector<std::pair<int, int>> parseBuckets(std::string const& text, int minRange, int maxRange) {
    std::vector<int> edges;
    std::string num;
    auto flush = [&] {
        if (!num.empty()) {
            int v = 0;
            for (char ch : num) v = v * 10 + (ch - '0');
            if (v > 0 && v < 100000) edges.push_back(v);
            num.clear();
        }
    };
    for (char ch : text) {
        if (ch >= '0' && ch <= '9') num += ch;
        else flush();
    }
    flush();
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());

    std::vector<std::pair<int, int>> out;
    int prev = 0;
    for (int edge : edges) {
        int lo = std::max(prev + 1, minRange);
        int hi = std::min(edge, maxRange);
        if (lo <= hi) out.push_back({lo, hi});
        prev = edge;
        if (prev >= maxRange) break;
    }
    if (prev < maxRange) {
        int lo = std::max(prev + 1, minRange);
        if (lo <= maxRange) out.push_back({lo, maxRange});
    }
    return out;
}

static char const* fontFile(std::string const& name) {
    if (name == "Chat Font") return "chatFont.fnt";
    if (name == "Gold Font") return "goldFont.fnt";
    return "bigFont.fnt";
}

// ---------------------------------------------------------------------------
// recorded inputs
// ---------------------------------------------------------------------------

struct InputEvent {
    int tick = 0;          // tick the input is processed on
    bool down = false;     // press or release
    int button = 1;        // GD button id (1 = jump, 2/3 = left/right)
    bool flag = false;     // 3rd handleButton argument, passed back unchanged
    float x = 0.f;         // player position when the input happened
    float y = 0.f;
    bool holdMode = true;  // player was in a mode where releasing matters (ship, wave, robot)

    // analysis results
    int status = 0;        // 0 = not analyzed, 1 = analyzed, 2 = unknown (desync)
    int early = 0;
    int late = 0;
    bool earlyCapped = false;
    bool lateCapped = false;

    // Ultra Precision results
    int uStatus = 0;       // 0 = none, 1 = done
    float uAvg = 0.f;      // average window over the previous click's possible timings
    int uMin = 0;
    int uMax = 0;
    int viable = -1;       // how many of this input's frames keep the next click passable (-1 = not checked)

    int window() const { return early + late + 1; }
    bool capped() const { return earlyCapped || lateCapped; }
};

static std::vector<InputEvent> sortedByTick(std::vector<InputEvent> list) {
    std::stable_sort(
        list.begin(), list.end(),
        [](InputEvent const& a, InputEvent const& b) { return a.tick < b.tick; }
    );
    return list;
}

static bool sameKey(InputEvent const& a, InputEvent const& b) {
    return a.button == b.button && a.flag == b.flag;
}

static size_t firstIndexAtOrAfter(std::vector<InputEvent> const& list, int tick) {
    auto it = std::lower_bound(
        list.begin(), list.end(), tick,
        [](InputEvent const& e, int t) { return e.tick < t; }
    );
    return static_cast<size_t>(it - list.begin());
}

// The number shown for an input. With Ultra Precision it's the average over
// the previous click's timings (with a range), minus any of this input's own
// frames that would make the next click impossible.
struct Shown {
    bool valid = false;
    bool over = false;
    float value = 0.f;
    int lo = 0;
    int hi = 0;
};

static Shown shownWindow(InputEvent const& e, Config const& cfg) {
    Shown s;
    if (e.status != 1) return s;
    s.valid = true;
    bool useUltra = cfg.ultra && e.uStatus == 1;
    float normal = e.capped() ? static_cast<float>(cfg.maxRange + 1) : static_cast<float>(e.window());
    s.value = useUltra ? e.uAvg : normal;
    s.lo = useUltra ? e.uMin : static_cast<int>(normal);
    s.hi = useUltra ? e.uMax : static_cast<int>(normal);
    if (cfg.ultra && e.viable >= 1 && !e.capped() && e.viable < e.window()) {
        int cut = e.window() - e.viable;
        s.value -= static_cast<float>(cut);
        s.lo -= cut;
        s.hi -= cut;
    }
    s.value = std::max(1.f, s.value);
    s.lo = std::max(1, s.lo);
    s.hi = std::max(1, s.hi);
    s.over = (!useUltra && e.capped()) || s.value > static_cast<float>(cfg.maxRange);
    return s;
}

static std::string formatWindow(float v) {
    char buf[32];
    if (std::abs(v - std::round(v)) < 0.05f) std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(std::round(v)));
    else std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

// ---------------------------------------------------------------------------
// global state
// ---------------------------------------------------------------------------

class FW {
public:
    static FW& get() {
        static FW instance;
        return instance;
    }

    // modes
    bool recording = false;
    bool replaying = false;
    bool analyzing = false;
    bool pendingAnalyze = false;

    // data
    std::string levelKey;
    std::vector<InputEvent> live;   // inputs of the attempt being recorded
    std::vector<InputEvent> run;    // last completed run (+ analysis results)
    int resultsVersion = 0;

    // input injection (replay + simulation)
    std::vector<InputEvent> const* injectList = nullptr;
    size_t injectIdx = 0;
    bool injecting = false;
    int lastTick = -1;
    std::vector<std::pair<int, bool>> pendingHolds;

    // simulation flags
    bool inSim = false;
    bool simDied = false;
    bool simEnd = false;

    // analysis progress (for the on-screen label)
    size_t progressDone = 0;
    size_t progressTotal = 0;

    // The analysis counts ticks itself instead of trusting the level time
    // after a checkpoint is loaded.
    int simTick = 0;

    // diagnostics
    int statTests = 0;
    long long statTicks = 0;
    int statDeaths = 0;
    int statRestores = 0;
    int statRestoreMismatch = 0;
    int statStepLogs = 0;
    float checkpointPlayerX = 0.f;
    float checkpointPlayerY = 0.f;
    std::chrono::steady_clock::time_point analysisStart;

    int tickNow(PlayLayer* pl) const {
        return analyzing ? simTick : currentTick(pl);
    }

    // -----------------------------------------------------------------------
    // files
    // -----------------------------------------------------------------------

    static std::string makeLevelKey(GJGameLevel* level) {
        if (!level) return "unknown";
        int id = level->m_levelID.value();
        if (id > 0) return std::to_string(id);
        std::string name = level->m_levelName.c_str();
        return "local_" + std::to_string(std::hash<std::string>{}(name));
    }

    std::filesystem::path runPath() const {
        return Mod::get()->getSaveDir() / ("run_" + levelKey + ".txt");
    }

    void save() {
        std::error_code ec;
        std::filesystem::create_directories(Mod::get()->getSaveDir(), ec);
        std::ofstream out(runPath());
        if (!out) return;
        out << "FW3 " << run.size() << "\n";
        for (auto const& e : run) {
            out << e.tick << ' ' << (e.down ? 1 : 0) << ' ' << e.button << ' ' << (e.flag ? 1 : 0)
                << ' ' << e.x << ' ' << e.y << ' ' << e.status << ' ' << e.early << ' ' << e.late
                << ' ' << (e.earlyCapped ? 1 : 0) << ' ' << (e.lateCapped ? 1 : 0)
                << ' ' << (e.holdMode ? 1 : 0)
                << ' ' << e.uStatus << ' ' << e.uAvg << ' ' << e.uMin << ' ' << e.uMax << ' ' << e.viable << "\n";
        }
    }

    void load() {
        run.clear();
        std::ifstream in(runPath());
        if (!in) return;
        std::string magic;
        size_t count = 0;
        in >> magic >> count;
        if (magic != "FW1" && magic != "FW2" && magic != "FW3") return;
        bool v2 = magic == "FW2" || magic == "FW3";
        bool v3 = magic == "FW3";
        for (size_t i = 0; i < count; ++i) {
            InputEvent e;
            int down = 0, flag = 0, ec = 0, lc = 0;
            if (!(in >> e.tick >> down >> e.button >> flag >> e.x >> e.y >> e.status >> e.early >> e.late >> ec >> lc)) {
                break;
            }
            e.down = down != 0;
            e.flag = flag != 0;
            e.earlyCapped = ec != 0;
            e.lateCapped = lc != 0;
            if (v2) {
                int hm = 1;
                if (!(in >> hm)) break;
                e.holdMode = hm != 0;
            }
            if (v3) {
                if (!(in >> e.uStatus >> e.uAvg >> e.uMin >> e.uMax >> e.viable)) break;
            }
            run.push_back(e);
        }
        resultsVersion++;
    }

    void clearRun() {
        run.clear();
        std::error_code ec;
        std::filesystem::remove(runPath(), ec);
        resultsVersion++;
    }

    // -----------------------------------------------------------------------
    // recording / injection
    // -----------------------------------------------------------------------

    static PlayerObject* playerFor(PlayLayer* pl, bool flag) {
        // The binding names the 3rd handleButton argument "isPlayer1"
        bool twoPlayers = pl->m_gameState.m_isDualMode ||
                          (pl->m_levelSettings && pl->m_levelSettings->m_twoPlayerMode);
        if (twoPlayers && !flag && pl->m_player2) return pl->m_player2;
        return pl->m_player1;
    }

    static bool releaseMatters(PlayerObject* p) {
        if (!p) return true;
        return p->m_isShip || p->m_isDart || p->m_isRobot;
    }

    void recordInput(PlayLayer* pl, bool down, int button, bool flag) {
        if (!down) {
            // a release with nothing pressed before it (e.g. from clicking the
            // pause menu) does nothing, so don't record it
            bool pressed = false;
            for (size_t k = live.size(); k-- > 0;) {
                if (live[k].button == button && live[k].flag == flag) {
                    pressed = live[k].down;
                    break;
                }
            }
            if (!pressed) return;
        }
        InputEvent e;
        e.tick = currentTick(pl);
        e.down = down;
        e.button = button;
        e.flag = flag;
        if (auto p = playerFor(pl, flag)) {
            e.x = p->getPositionX();
            e.y = p->getPositionY();
            e.holdMode = releaseMatters(p);
        }
        // left/right in platformer always matter
        if (button != 1) e.holdMode = true;
        live.push_back(e);
    }

    void onNewTick(PlayLayer* pl, int tick) {
        if (!pendingHolds.empty()) {
            auto holds = std::move(pendingHolds);
            pendingHolds.clear();
            for (auto const& hold : holds) {
                injecting = true;
                pl->handleButton(true, hold.first, hold.second);
                injecting = false;
            }
        }
        if (!injectList) return;
        auto const& list = *injectList;
        while (injectIdx < list.size() && list[injectIdx].tick <= tick) {
            auto const& e = list[injectIdx];
            if (injectList == &run) {
                // keep circle positions in sync with what the analysis saw
                if (auto p = playerFor(pl, e.flag)) {
                    run[injectIdx].x = p->getPositionX();
                    run[injectIdx].y = p->getPositionY();
                    run[injectIdx].holdMode = e.button != 1 || releaseMatters(p);
                }
            }
            injecting = true;
            pl->handleButton(e.down, e.button, e.flag);
            injecting = false;
            ++injectIdx;
        }
    }

    void startReplayFrom(int tick) {
        injectList = &run;
        injectIdx = firstIndexAtOrAfter(run, tick);
    }

    // -----------------------------------------------------------------------
    // analysis
    // -----------------------------------------------------------------------

    enum class Phase { Advance, Baseline, Early, Late, UltraAdvance, UltraPrep, UltraAlt };

    Phase phase = Phase::Advance;
    size_t cur = 0;
    std::vector<int> checkpointTicks;
    std::vector<bool> heldAfter;   // anything held after input k
    Ref<CheckpointObject> checkpoint;
    int checkpointTick = -1;
    int shift = 1;
    int cap = 20;
    int maxSurvive = 240;
    int grace = 0;
    int budgetMs = 50;
    bool analyzeReleases = true;
    std::vector<InputEvent> testList;
    bool wasPractice = false;
    int savedAttempts = 0;
    int savedLevelAttempts = 0;
    int savedLevelJumps = 0;
    int savedJumps = 0;

    // --- Ultra Precision state
    struct PSig {
        float v[16] = {};
        bool same(PSig const& o) const {
            for (int i = 0; i < 16; ++i) {
                if (std::abs(v[i] - o.v[i]) > 0.001f) return false;
            }
            return true;
        }
    };
    struct SigResult {
        PSig sig;
        bool possible = false;
        float value = 0.f;
    };
    struct WinResult {
        bool possible = false;
        bool capped = false;
        int early = 0;
        int late = 0;
    };

    bool recovering = false;    // currently re-replaying from the level start after a desync
    int statRecoveries = 0;

    bool ultraOn = false;
    bool inUltra = false;
    bool simError = false;
    std::vector<size_t> ultraA;   // previous click
    std::vector<size_t> ultraB;   // click being measured
    size_t uIdx = 0;
    std::vector<int> uOffsets;
    size_t uAlt = 0;
    std::vector<float> uSamples;
    int uNotViable = 0;
    bool uCanConverge = false;
    int uSB = 0;
    PSig uOrigSig;
    std::vector<SigResult> uSigCache;
    std::vector<InputEvent> uBase;        // run with the previous click moved (unsorted)
    std::vector<InputEvent> uBaseSorted;
    Ref<CheckpointObject> altCheckpoint;
    int statUltraPairs = 0;
    int statUltraReused = 0;
    int statUltraImpossible = 0;

    bool isAnalyzable(size_t i) const {
        return run[i].down || (analyzeReleases && run[i].holdMode);
    }

    size_t nextAnalyzable(size_t from) const {
        size_t i = from;
        while (i < run.size() && !isAnalyzable(i)) ++i;
        return i;
    }

    bool heldAtTick(int tick) const {
        size_t idx = firstIndexAtOrAfter(run, tick);
        if (idx == 0) return false;
        return heldAfter[idx - 1];
    }

    std::vector<std::pair<int, bool>> heldPairsAt(int tick) const {
        std::map<std::pair<int, bool>, bool> state;
        for (auto const& e : run) {
            if (e.tick >= tick) break;
            state[{e.button, e.flag}] = e.down;
        }
        std::vector<std::pair<int, bool>> out;
        for (auto const& kv : state) {
            if (kv.second) out.push_back(kv.first);
        }
        return out;
    }

    void computeCheckpoints(int startTick) {
        // which buttons are held after each input
        heldAfter.assign(run.size(), false);
        std::map<std::pair<int, bool>, bool> state;
        int heldCount = 0;
        for (size_t k = 0; k < run.size(); ++k) {
            auto key = std::make_pair(run[k].button, run[k].flag);
            bool was = state[key];
            if (run[k].down && !was) heldCount++;
            if (!run[k].down && was) heldCount--;
            state[key] = run[k].down;
            heldAfter[k] = heldCount > 0;
        }

        // checkpoint for each input: a bit before its earliest possible shift,
        // at a moment where nothing is held (looking back up to 10 seconds).
        // Restoring a checkpoint in the middle of a hold needs an extra
        // press, which can change what happens (e.g. swing, robot, orbs).
        checkpointTicks.assign(run.size(), startTick);
        for (size_t i = 0; i < run.size(); ++i) {
            int base = std::max(startTick, run[i].tick - cap - 2);
            int chosen = base;
            for (int c = base; c >= startTick && c >= base - 2400; --c) {
                if (!heldAtTick(c)) {
                    chosen = c;
                    break;
                }
            }
            checkpointTicks[i] = chosen;
        }
        // must never go backwards (we only keep one checkpoint at a time)
        for (size_t i = run.size(); i-- > 1;) {
            checkpointTicks[i - 1] = std::min(checkpointTicks[i - 1], checkpointTicks[i]);
        }
        int held = 0;
        for (size_t i = 0; i < run.size(); ++i) {
            if (heldAtTick(checkpointTicks[i])) held++;
        }
        log::info("[FW] checkpoints: {} of {} inputs still need one in the middle of a hold", held, run.size());
    }

    void startAnalysis(PlayLayer* pl) {
        pendingAnalyze = false;

        // drop releases that have no press before them (they do nothing)
        {
            std::map<std::pair<int, bool>, bool> held;
            std::vector<InputEvent> cleaned;
            for (auto const& e : run) {
                auto key = std::make_pair(e.button, e.flag);
                if (!e.down && !held[key]) continue;
                held[key] = e.down;
                cleaned.push_back(e);
            }
            run = std::move(cleaned);
        }
        if (run.empty()) return;

        auto cfg = readConfig();
        cap = std::max(1, cfg.maxRange);
        maxSurvive = std::max(1, cfg.maxSurvive);
        grace = std::max(0, cfg.grace);
        budgetMs = std::max(5, cfg.budgetMs);
        analyzeReleases = cfg.analyzeReleases;
        ultraOn = cfg.ultra;
        inUltra = false;
        simError = false;
        recovering = false;
        statRecoveries = 0;

        for (auto& e : run) {
            e.status = 0;
            e.early = 0;
            e.late = 0;
            e.earlyCapped = false;
            e.lateCapped = false;
            e.uStatus = 0;
            e.viable = -1;
        }
        resultsVersion++;

        progressDone = 0;
        progressTotal = 0;
        for (size_t i = 0; i < run.size(); ++i) {
            if (isAnalyzable(i)) progressTotal++;
        }

        analyzing = true;
        recording = false;
        wasPractice = pl->m_isPracticeMode;
        savedAttempts = pl->m_attempts;
        savedJumps = pl->m_jumps;
        savedLevelAttempts = pl->m_level ? pl->m_level->m_attempts.value() : 0;
        savedLevelJumps = pl->m_level ? pl->m_level->m_jumps.value() : 0;

        injectList = nullptr;
        pendingHolds.clear();
        checkpoint = static_cast<CheckpointObject*>(nullptr);
        checkpointTick = -1;

        if (!wasPractice) pl->togglePracticeMode(true);
        pl->removeAllCheckpoints();
        lastTick = -1;
        pl->resetLevel();

        int t0 = currentTick(pl);
        simTick = t0;
        computeCheckpoints(t0);

        statTests = 0;
        statTicks = 0;
        statDeaths = 0;
        statRestores = 0;
        statRestoreMismatch = 0;
        statStepLogs = 0;
        analysisStart = std::chrono::steady_clock::now();
        log::info(
            "[FW] analysis start: {} inputs, {} to analyze, start tick {}, levelTime {:.5f}, cap {}, max survive {}, grace {}",
            run.size(), progressTotal, t0, pl->m_gameState.m_levelTime, cap, maxSurvive, grace
        );
        log::info(
            "[FW] first inputs: {}",
            [&] {
                std::string out;
                for (size_t i = 0; i < std::min<size_t>(run.size(), 8); ++i) {
                    out += fmt::format("[t{} {} b{} f{}] ", run[i].tick, run[i].down ? "down" : "up", run[i].button, run[i].flag ? 1 : 0);
                }
                return out;
            }()
        );

        cur = nextAnalyzable(0);
        if (cur >= run.size()) {
            finish(pl, "Nothing to analyze.");
            return;
        }
        injectList = &run;
        injectIdx = firstIndexAtOrAfter(run, t0);
        phase = Phase::Advance;
    }

    // advance the game by exactly one tick
    bool stepTick(PlayLayer* pl) {
        unsigned int p0 = pl->m_gameState.m_currentProgress;
        double lt0 = pl->m_gameState.m_levelTime;
        for (int i = 0; i < 4; ++i) {
            inSim = true;
            pl->update(1.f / 240.f);
            inSim = false;
            unsigned int p1 = pl->m_gameState.m_currentProgress;
            double lt1 = pl->m_gameState.m_levelTime;
            if (p1 != p0 || lt1 != lt0 || simDied) {
                int ticks = static_cast<int>(std::lround((lt1 - lt0) * 240.0));
                if (ticks < 1) ticks = 1;
                if (statStepLogs < 12) {
                    statStepLogs++;
                    log::info(
                        "[FW] step: updates {} progress {}->{} levelTime {:.5f}->{:.5f} ticks {} simTick {}",
                        i + 1, p0, p1, lt0, lt1, ticks, simTick
                    );
                }
                simTick += ticks;
                statTicks += ticks;
                return true;
            }
        }
        log::warn("[FW] game did not advance (simTick {}, progress {}, levelTime {:.5f})", simTick, p0, lt0);
        return false;
    }

    void takeCheckpoint(PlayLayer* pl) {
        pl->removeAllCheckpoints();
        checkpoint = pl->createCheckpoint();
        if (checkpoint) pl->storeCheckpoint(checkpoint);
        checkpointTick = simTick;
        if (pl->m_player1) {
            checkpointPlayerX = pl->m_player1->getPositionX();
            checkpointPlayerY = pl->m_player1->getPositionY();
        }
    }

    int restoreCheckpoint(PlayLayer* pl) {
        return restoreFrom(pl, checkpoint, checkpointTick);
    }

    int restoreFrom(PlayLayer* pl, CheckpointObject* cp, int cpTick) {
        pl->removeAllCheckpoints();
        if (cp) pl->storeCheckpoint(cp);
        lastTick = -1;
        pl->resetLevel();
        simTick = cpTick;
        statRestores++;
        if (cp == static_cast<CheckpointObject*>(checkpoint) && pl->m_player1) {
            float dx = pl->m_player1->getPositionX() - checkpointPlayerX;
            float dy = pl->m_player1->getPositionY() - checkpointPlayerY;
            bool mismatch = std::abs(dx) > 0.01f || std::abs(dy) > 0.01f;
            if (mismatch) statRestoreMismatch++;
            if (statRestores <= 5 || (mismatch && statRestoreMismatch <= 5)) {
                log::info(
                    "[FW] restore #{}: checkpoint tick {}, levelTime tick now {}, player dx {:.3f} dy {:.3f}",
                    statRestores, checkpointTick, currentTick(pl), dx, dy
                );
            }
        }
        pendingHolds = heldPairsAt(simTick);
        return simTick;
    }

    // 0 = survived, 1 = died, -1 = simulation error
    int runSim(PlayLayer* pl, std::vector<InputEvent> const& list, int horizon) {
        return runSimFrom(pl, checkpoint, checkpointTick, list, horizon);
    }

    int runSimFrom(PlayLayer* pl, CheckpointObject* cp, int cpTick, std::vector<InputEvent> const& list, int horizon) {
        int t = restoreFrom(pl, cp, cpTick);
        injectList = &list;
        injectIdx = firstIndexAtOrAfter(list, t);
        simDied = false;
        simEnd = false;
        statTests++;
        while (simTick <= horizon) {
            if (!stepTick(pl)) return -1;
            if (simDied) {
                statDeaths++;
                return 1;
            }
            if (simEnd || pl->m_levelEndAnimationStarted) return 0;
        }
        return 0;
    }

    // Build testList with run[cur] moved by delta ticks. False if not possible.
    bool buildShift(int delta) {
        return buildShiftOn(run, cur, delta, checkpointTick, testList, true);
    }

    // index of the release that belongs to the press at idx (or base.size())
    static size_t matchingRelease(std::vector<InputEvent> const& base, size_t idx) {
        for (size_t k = idx + 1; k < base.size(); ++k) {
            if (sameKey(base[k], base[idx])) return base[k].down ? base.size() : k;
        }
        return base.size();
    }

    // Copy of base with base[idx] moved by delta ticks (a press takes its
    // release with it). Neighbours are found by index, so base may be
    // unsorted as long as each button's own inputs are in order.
    bool buildShiftOn(
        std::vector<InputEvent> const& base, size_t idx, int delta, int minTick,
        std::vector<InputEvent>& out, bool sortOut
    ) {
        auto const& e = base[idx];
        int newTick = e.tick + delta;
        if (newTick < minTick) return false;

        constexpr int none = std::numeric_limits<int>::max();
        out = base;

        if (e.down) {
            int prevRelease = std::numeric_limits<int>::min();
            for (size_t k = idx; k-- > 0;) {
                if (sameKey(base[k], e)) {
                    prevRelease = base[k].tick;
                    break;
                }
            }
            if (newTick <= prevRelease) return false;

            size_t release = matchingRelease(base, idx);
            if (release < base.size()) {
                int nextPress = none;
                for (size_t k = release + 1; k < base.size(); ++k) {
                    if (sameKey(base[k], e)) {
                        nextPress = base[k].tick;
                        break;
                    }
                }
                int newRelease = base[release].tick + delta;
                if (nextPress != none && newRelease >= nextPress) return false;
                out[release].tick = newRelease;
            }
        } else {
            int press = std::numeric_limits<int>::min();
            for (size_t k = idx; k-- > 0;) {
                if (sameKey(base[k], e)) {
                    press = base[k].tick;
                    break;
                }
            }
            int nextPress = none;
            for (size_t k = idx + 1; k < base.size(); ++k) {
                if (sameKey(base[k], e)) {
                    nextPress = base[k].tick;
                    break;
                }
            }
            if (newTick <= press) return false;
            if (nextPress != none && newTick >= nextPress) return false;
        }

        out[idx].tick = newTick;
        if (sortOut) out = sortedByTick(std::move(out));
        return true;
    }

    // How long a moved input has to survive: until shortly after the next
    // click of the same player (so later fixed inputs don't get blamed), but
    // never longer than maxSurvive ticks.
    int horizonFor(int delta) const {
        return horizonOn(run, cur, delta);
    }

    int horizonOn(std::vector<InputEvent> const& base, size_t idx, int delta) const {
        auto const& e = base[idx];
        int start = std::max(e.tick, e.tick + delta);
        int end = start + maxSurvive;
        for (size_t k = idx + 1; k < base.size(); ++k) {
            if (base[k].down && base[k].flag == e.flag) {
                end = std::min(end, std::max(start + 4, base[k].tick + grace));
                break;
            }
        }
        return end;
    }

    void nextInput(PlayLayer* pl) {
        progressDone++;
        if (progressDone <= 40) {
            auto const& e = run[cur];
            log::info(
                "[FW] input #{} tick {} {} b{}: checkpoint {} status {} early {}{} late {}{}",
                cur, e.tick, e.down ? "down" : "up", e.button, checkpointTick, e.status,
                e.early, e.earlyCapped ? "+" : "", e.late, e.lateCapped ? "+" : ""
            );
        }
        size_t next = nextAnalyzable(cur + 1);
        if (next >= run.size()) {
            if (ultraOn) startUltra(pl);
            else finish(pl, "");
            return;
        }
        cur = next;
        if (checkpointTicks[cur] != checkpointTick) {
            int t = restoreCheckpoint(pl);
            injectList = &run;
            injectIdx = firstIndexAtOrAfter(run, t);
            phase = Phase::Advance;
        } else {
            phase = Phase::Baseline;
        }
    }


    // =======================================================================
    // Ultra Precision: re-measure each click for every other timing the
    // previous click could have used.
    // =======================================================================

    float normalValue(InputEvent const& e) const {
        return e.capped() ? static_cast<float>(cap + 1) : static_cast<float>(e.window());
    }

    static void fillPlayer(float* v, PlayerObject* p) {
        if (!p) return;
        v[0] = p->getPositionX();
        v[1] = p->getPositionY();
        v[2] = static_cast<float>(p->m_yVelocity);
        v[3] = p->getRotation();
        int flags = (p->m_isShip ? 1 : 0) | (p->m_isBird ? 2 : 0) | (p->m_isBall ? 4 : 0) |
                    (p->m_isDart ? 8 : 0) | (p->m_isRobot ? 16 : 0) | (p->m_isSpider ? 32 : 0) |
                    (p->m_isSwing ? 64 : 0) | (p->m_isUpsideDown ? 128 : 0) |
                    (p->m_isOnGround ? 256 : 0) | (p->m_isSideways ? 512 : 0) |
                    (p->m_isGoingLeft ? 1024 : 0) | (p->m_isDashing ? 2048 : 0);
        v[4] = static_cast<float>(flags);
        v[5] = p->m_vehicleSize;
        v[6] = p->m_playerSpeed;
    }

    PSig playerSig(PlayLayer* pl) const {
        PSig s;
        fillPlayer(s.v, pl->m_player1);
        if (pl->m_gameState.m_isDualMode) fillPlayer(s.v + 8, pl->m_player2);
        return s;
    }

    void startUltra(PlayLayer* pl) {
        inUltra = true;
        ultraA.clear();
        ultraB.clear();
        statUltraPairs = 0;
        statUltraReused = 0;
        statUltraImpossible = 0;

        // every analyzed input starts with its normal result
        for (auto& e : run) {
            e.viable = -1;
            if (e.status == 1) {
                e.uStatus = 1;
                e.uAvg = normalValue(e);
                e.uMin = e.uMax = static_cast<int>(e.uAvg);
            } else {
                e.uStatus = 0;
            }
        }

        // pairs: previous counted input of the same player -> this input
        for (size_t b = 0; b < run.size(); ++b) {
            if (!isAnalyzable(b) || run[b].status != 1 || run[b].capped()) continue;
            size_t a = b;
            bool found = false;
            while (a-- > 0) {
                if (isAnalyzable(a) && run[a].flag == run[b].flag) {
                    found = true;
                    break;
                }
            }
            if (!found || run[a].status != 1) continue;
            if (run[a].early + run[a].late == 0) continue; // nothing to vary
            ultraA.push_back(a);
            ultraB.push_back(b);
        }

        log::info("[FW] ultra start: {} pairs to check", ultraB.size());
        if (ultraB.empty()) {
            finish(pl, "");
            return;
        }

        progressDone = 0;
        progressTotal = ultraB.size();
        uIdx = 0;

        // start again from the beginning of the level
        pl->removeAllCheckpoints();
        checkpoint = static_cast<CheckpointObject*>(nullptr);
        checkpointTick = -1;
        lastTick = -1;
        pl->resetLevel();
        simTick = currentTick(pl);
        injectList = &run;
        injectIdx = firstIndexAtOrAfter(run, simTick);
        pendingHolds.clear();
        phase = Phase::UltraAdvance;
    }

    void nextUltra(PlayLayer* pl) {
        progressDone++;
        uIdx++;
        if (uIdx >= ultraB.size()) {
            finish(pl, "");
            return;
        }
        int target = checkpointTicks[ultraA[uIdx]];
        if (target != checkpointTick) {
            int t = restoreCheckpoint(pl);
            injectList = &run;
            injectIdx = firstIndexAtOrAfter(run, t);
            phase = Phase::UltraAdvance;
        } else {
            phase = Phase::UltraPrep;
        }
    }

    // test the click at index b of base placed on absolute tick T
    // 0 = survived, 1 = died, -2 = not allowed (would pass a neighbour), -1 = error
    int testAt(PlayLayer* pl, std::vector<InputEvent> const& base, size_t b, int T, CheckpointObject* cp, int cpTick) {
        int delta = T - base[b].tick;
        if (!buildShiftOn(base, b, delta, cpTick, testList, true)) return -2;
        int r = runSimFrom(pl, cp, cpTick, testList, horizonOn(base, b, delta));
        if (r < 0) simError = true;
        return r;
    }

    // walk outward from the anchor in one direction; returns safe distance
    int expandSide(
        PlayLayer* pl, std::vector<InputEvent> const& base, size_t b, int anchor, int dir,
        int guess, int limit, CheckpointObject* cp, int cpTick, bool& capped
    ) {
        auto safeAt = [&](int d) { return testAt(pl, base, b, anchor + dir * d, cp, cpTick); };
        auto walkOut = [&](int from) {
            int d = from;
            while (true) {
                if (d >= limit) {
                    capped = true;
                    return d;
                }
                int r = safeAt(d + 1);
                if (simError) return d;
                if (r != 0) return d;
                d++;
            }
        };
        if (limit <= 0) {
            capped = true;
            return 0;
        }
        if (guess >= 1 && guess <= limit) {
            // start at the edge normal mode found
            int r = safeAt(guess);
            if (simError) return 0;
            if (r == 0) {
                if (guess >= limit) {
                    capped = true;
                    return guess;
                }
                int r2 = safeAt(guess + 1);
                if (simError) return guess;
                if (r2 != 0) return guess;
                return walkOut(guess + 1);
            }
            for (int d = guess - 1; d >= 1; --d) {
                int ri = safeAt(d);
                if (simError) return 0;
                if (ri == 0) return d;
            }
            return 0;
        }
        return walkOut(0);
    }

    WinResult findWindow(
        PlayLayer* pl, std::vector<InputEvent> const& base, size_t b, int prevShift,
        CheckpointObject* cp, int cpTick
    ) {
        WinResult res;
        int t0 = run[b].tick;

        // find a tick that works: original tick, then shifted like the
        // previous click, then spreading outward
        std::vector<int> cands;
        auto addCand = [&](int t) {
            if (t < cpTick) return;
            if (std::find(cands.begin(), cands.end(), t) == cands.end()) cands.push_back(t);
        };
        addCand(t0);
        addCand(t0 + prevShift);
        for (int k = 1; k <= cap; ++k) {
            addCand(t0 - k);
            addCand(t0 + k);
            addCand(t0 + prevShift - k);
            addCand(t0 + prevShift + k);
        }
        int anchor = 0;
        bool found = false;
        for (int t : cands) {
            int r = testAt(pl, base, b, t, cp, cpTick);
            if (simError) return res;
            if (r == 0) {
                anchor = t;
                found = true;
                break;
            }
        }
        if (!found) return res;
        res.possible = true;

        bool cappedE = false, cappedL = false;
        res.early = expandSide(pl, base, b, anchor, -1, run[b].early, cap, cp, cpTick, cappedE);
        if (simError) return res;
        res.late = expandSide(pl, base, b, anchor, 1, run[b].late, cap - res.early, cp, cpTick, cappedL);
        if (simError) return res;
        res.capped = cappedE || cappedL || res.early + res.late + 1 > cap;
        return res;
    }

    void finalizeUltraPair() {
        size_t a = ultraA[uIdx];
        size_t b = ultraB[uIdx];
        auto& eb = run[b];
        float sum = 0.f, lo = 1e9f, hi = 0.f;
        for (float v : uSamples) {
            sum += v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        if (!uSamples.empty()) {
            eb.uStatus = 1;
            eb.uAvg = sum / static_cast<float>(uSamples.size());
            eb.uMin = static_cast<int>(lo);
            eb.uMax = static_cast<int>(hi);
        }
        run[a].viable = std::max(1, run[a].window() - uNotViable);
        if (progressDone < 40) {
            log::info(
                "[FW] ultra #{} (prev #{}): normal {} -> avg {:.2f} range {}-{} from {} timings, prev viable {}/{}",
                b, a, normalValue(eb), eb.uAvg, eb.uMin, eb.uMax, uSamples.size(), run[a].viable, run[a].window()
            );
        }
    }

    void ultraUnit(PlayLayer* pl) {
        switch (phase) {
            case Phase::UltraAdvance: {
                int target = checkpointTicks[ultraA[uIdx]];
                if (simTick >= target) {
                    takeCheckpoint(pl);
                    if (!checkpoint) {
                        finish(pl, "Couldn't create a practice checkpoint.");
                        return;
                    }
                    recovering = false;
                    phase = Phase::UltraPrep;
                    return;
                }
                simDied = false;
                simEnd = false;
                if (!stepTick(pl)) {
                    finish(pl, "The game stopped advancing during Ultra Precision.");
                    return;
                }
                if (simDied && tryRecover(pl)) return;
                if (simDied || simEnd || pl->m_levelEndAnimationStarted) {
                    finish(pl, "The replay went out of sync during Ultra Precision.");
                    return;
                }
                return;
            }
            case Phase::UltraPrep: {
                size_t a = ultraA[uIdx];
                size_t b = ultraB[uIdx];
                uOffsets.clear();
                for (int o = -run[a].early; o <= run[a].late; ++o) {
                    if (o != 0) uOffsets.push_back(o);
                }
                uAlt = 0;
                uSamples.clear();
                uSamples.push_back(normalValue(run[b])); // the timing you actually used
                uNotViable = 0;
                uSigCache.clear();

                // latest tick the moved previous click can touch
                int aMax = run[a].tick + run[a].late;
                if (run[a].down) {
                    size_t r = matchingRelease(run, a);
                    if (r < run.size()) aMax = std::max(aMax, run[r].tick + run[a].late);
                }
                uSB = run[b].tick - cap - 1;
                uCanConverge = uSB > aMax + 1 && uSB > checkpointTick;
                if (uCanConverge) {
                    // where the original run is just before this click
                    restoreCheckpoint(pl);
                    injectList = &run;
                    injectIdx = firstIndexAtOrAfter(run, simTick);
                    simDied = false;
                    simEnd = false;
                    while (simTick < uSB) {
                        if (!stepTick(pl)) {
                            finish(pl, "The game stopped advancing during Ultra Precision.");
                            return;
                        }
                        if (simDied || simEnd) break;
                    }
                    if (simDied || simEnd) uCanConverge = false;
                    else uOrigSig = playerSig(pl);
                }
                phase = Phase::UltraAlt;
                return;
            }
            case Phase::UltraAlt: {
                if (uAlt >= uOffsets.size()) {
                    finalizeUltraPair();
                    nextUltra(pl);
                    return;
                }
                size_t a = ultraA[uIdx];
                size_t b = ultraB[uIdx];
                int o = uOffsets[uAlt++];
                if (!buildShiftOn(run, a, o, checkpointTick, uBase, false)) return;
                uBaseSorted = sortedByTick(uBase);

                CheckpointObject* fromCp = checkpoint;
                int fromTick = checkpointTick;
                PSig sig;
                if (uCanConverge) {
                    restoreCheckpoint(pl);
                    injectList = &uBaseSorted;
                    injectIdx = firstIndexAtOrAfter(uBaseSorted, simTick);
                    simDied = false;
                    simEnd = false;
                    while (simTick < uSB) {
                        if (!stepTick(pl)) {
                            finish(pl, "The game stopped advancing during Ultra Precision.");
                            return;
                        }
                        if (simDied || simEnd) break;
                    }
                    if (simDied) {
                        uNotViable++;
                        statUltraImpossible++;
                        return;
                    }
                    sig = playerSig(pl);
                    if (sig.same(uOrigSig)) {
                        // same spot as your real run: same result, no tests needed
                        uSamples.push_back(normalValue(run[b]));
                        statUltraReused++;
                        return;
                    }
                    for (auto const& c : uSigCache) {
                        if (c.sig.same(sig)) {
                            if (c.possible) uSamples.push_back(c.value);
                            else uNotViable++;
                            statUltraReused++;
                            return;
                        }
                    }
                    altCheckpoint = pl->createCheckpoint();
                    if (altCheckpoint) {
                        fromCp = altCheckpoint;
                        fromTick = simTick;
                    }
                }

                simError = false;
                WinResult w = findWindow(pl, uBase, b, o, fromCp, fromTick);
                if (simError) {
                    finish(pl, "The game stopped advancing during Ultra Precision.");
                    return;
                }
                statUltraPairs++;
                float value = w.capped ? static_cast<float>(cap + 1) : static_cast<float>(w.early + w.late + 1);
                if (w.possible) uSamples.push_back(value);
                else {
                    uNotViable++;
                    statUltraImpossible++;
                }
                if (uCanConverge) uSigCache.push_back({sig, w.possible, value});
                return;
            }
            default:
                return;
        }
    }

    // The replay from a checkpoint died. Try once more by replaying the run
    // from the very start of the level (slower, but no checkpoint involved).
    bool tryRecover(PlayLayer* pl) {
        if (recovering) return false;
        recovering = true;
        statRecoveries++;
        log::info("[FW] replay died at tick {} after checkpoint {} - replaying from the level start", simTick, checkpointTick);
        pl->removeAllCheckpoints();
        checkpoint = static_cast<CheckpointObject*>(nullptr);
        checkpointTick = -1;
        lastTick = -1;
        pl->resetLevel();
        simTick = currentTick(pl);
        injectList = &run;
        injectIdx = firstIndexAtOrAfter(run, simTick);
        pendingHolds.clear();
        simDied = false;
        simEnd = false;
        return true;
    }

    void markRestUnknown(size_t from) {
        for (size_t i = from; i < run.size(); ++i) {
            if (isAnalyzable(i) && run[i].status == 0) run[i].status = 2;
        }
    }

    void workUnit(PlayLayer* pl) {
        if (phase == Phase::UltraAdvance || phase == Phase::UltraPrep || phase == Phase::UltraAlt) {
            ultraUnit(pl);
            return;
        }
        switch (phase) {
            case Phase::Advance: {
                if (simTick >= checkpointTicks[cur]) {
                    takeCheckpoint(pl);
                    if (!checkpoint) {
                        finish(pl, "Couldn't create a practice checkpoint.");
                        return;
                    }
                    recovering = false;
                    phase = Phase::Baseline;
                    return;
                }
                simDied = false;
                simEnd = false;
                if (!stepTick(pl)) {
                    finish(pl, "The game stopped advancing during the replay.");
                    return;
                }
                if (simDied) {
                    if (tryRecover(pl)) return;
                    markRestUnknown(cur);
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "The replay died at tick %d (desync).", simTick);
                    finish(pl, buf);
                    return;
                }
                if (simEnd || pl->m_levelEndAnimationStarted) {
                    markRestUnknown(cur);
                    finish(pl, "Reached the end before every input was analyzed.");
                    return;
                }
                return;
            }
            case Phase::Baseline: {
                int r = runSim(pl, run, horizonFor(0));
                if (r < 0) {
                    finish(pl, "The game stopped advancing during a test.");
                    return;
                }
                if (r == 1) {
                    // the unmodified run doesn't survive from this checkpoint
                    run[cur].status = 2;
                    nextInput(pl);
                    return;
                }
                phase = Phase::Early;
                shift = 1;
                return;
            }
            case Phase::Early: {
                if (shift > cap) {
                    run[cur].earlyCapped = true;
                    phase = Phase::Late;
                    shift = 1;
                    return;
                }
                if (!buildShift(-shift)) {
                    phase = Phase::Late;
                    shift = 1;
                    return;
                }
                int r = runSim(pl, testList, horizonFor(-shift));
                if (r < 0) {
                    finish(pl, "The game stopped advancing during a test.");
                    return;
                }
                if (r == 0) {
                    run[cur].early = shift;
                    shift++;
                } else {
                    phase = Phase::Late;
                    shift = 1;
                }
                return;
            }
            case Phase::Late: {
                int limit = cap - run[cur].early;
                bool done = false;
                if (shift > limit) {
                    run[cur].lateCapped = true;
                    done = true;
                } else if (!buildShift(shift)) {
                    done = true;
                } else {
                    int r = runSim(pl, testList, horizonFor(shift));
                    if (r < 0) {
                        finish(pl, "The game stopped advancing during a test.");
                        return;
                    }
                    if (r == 0) {
                        run[cur].late = shift;
                        shift++;
                    } else {
                        done = true;
                    }
                }
                if (done) {
                    run[cur].status = 1;
                    nextInput(pl);
                }
                return;
            }
        }
    }

    void analysisFrame(PlayLayer* pl) {
        if (pl->m_isPaused) {
            finish(pl, "Analysis cancelled.");
            return;
        }
        auto start = std::chrono::steady_clock::now();
        while (analyzing) {
            workUnit(pl);
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start
            ).count();
            if (elapsed >= budgetMs) break;
        }
    }

    void finish(PlayLayer* pl, std::string const& reason) {
        analyzing = false;
        injectList = nullptr;
        pendingHolds.clear();
        inSim = false;
        simDied = false;
        simEnd = false;

        pl->removeAllCheckpoints();
        checkpoint = static_cast<CheckpointObject*>(nullptr);
        altCheckpoint = static_cast<CheckpointObject*>(nullptr);
        checkpointTick = -1;
        if (!wasPractice) pl->togglePracticeMode(false);
        lastTick = -1;
        pl->resetLevel();

        // don't leave thousands of fake attempts/jumps in the stats
        pl->m_attempts = savedAttempts;
        pl->m_jumps = savedJumps;
        if (pl->m_level) {
            pl->m_level->m_attempts = savedLevelAttempts;
            pl->m_level->m_jumps = savedLevelJumps;
        }

        if (replaying) startReplayFrom(currentTick(pl));

        resultsVersion++;
        save();

        int ok = 0, unknown = 0, tight = 0, over = 0;
        auto cfg = readConfig();
        for (auto const& e : run) {
            if (e.status == 1) {
                ok++;
                auto sw = shownWindow(e, cfg);
                if (sw.over) over++;
                else if (sw.value >= static_cast<float>(cfg.minRange)) tight++;
            }
            if (e.status == 2) unknown++;
        }
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - analysisStart).count();
        std::string msg = reason.empty() ? std::string("Analysis done.") : reason;
        char buf[512];
        std::snprintf(
            buf, sizeof(buf),
            "\nAnalyzed: %d | in range: %d | over max: %d | unknown: %d"
            "\nTests: %d | deaths: %d | ticks: %lld | %.1fs"
            "\nRestores: %d (moved: %d) | re-synced: %d",
            ok, tight, over, unknown, statTests, statDeaths, statTicks, secs,
            statRestores, statRestoreMismatch, statRecoveries
        );
        msg += buf;
        if (inUltra) {
            std::snprintf(
                buf, sizeof(buf), "\nUltra: %zu clicks | %d timings tested | %d reused | %d break the next click",
                ultraB.size(), statUltraPairs, statUltraReused, statUltraImpossible
            );
            msg += buf;
        } else if (ultraOn) {
            msg += "\nUltra Precision didn't run.";
        }
        inUltra = false;
        log::info("[FW] {}", msg);
        // pause so the level doesn't start playing behind the popup
        if (!pl->m_isPaused) pl->pauseGame(false);
        FLAlertLayer::create("Frame Windows", msg.c_str(), "OK")->show();
    }

    void abandon() {
        // PlayLayer is going away
        analyzing = false;
        pendingAnalyze = false;
        injectList = nullptr;
        pendingHolds.clear();
        inSim = false;
        checkpoint = static_cast<CheckpointObject*>(nullptr);
        altCheckpoint = static_cast<CheckpointObject*>(nullptr);
        inUltra = false;
        recording = false;
        replaying = false;
    }
};

// ---------------------------------------------------------------------------
// ding
// ---------------------------------------------------------------------------

class Ding {
    FMOD::Sound* m_sound = nullptr;
    bool m_tried = false;

public:
    static Ding& get() {
        static Ding instance;
        return instance;
    }

    // 1 frame = low ding, maxRange frames = high ding (snapped to semitones)
    void play(float window, int maxRange, float volume) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (!engine || !engine->m_system) return;
        if (!m_tried) {
            m_tried = true;
            auto path = (Mod::get()->getResourcesDir() / "ding.wav").string();
            if (engine->m_system->createSound(path.c_str(), FMOD_DEFAULT, nullptr, &m_sound) != FMOD_OK) {
                log::warn("[FW] couldn't load ding sound from {}", path);
                m_sound = nullptr;
            }
        }
        if (!m_sound) return;

        int m = std::max(2, maxRange);
        float t = std::clamp((window - 1.f) / static_cast<float>(m - 1), 0.f, 1.f);
        float semitones = std::round(-12.f + 24.f * t);
        float pitch = std::pow(2.f, semitones / 12.f);

        FMOD::Channel* channel = nullptr;
        engine->m_system->playSound(m_sound, nullptr, true, &channel);
        if (channel) {
            channel->setPitch(pitch);
            channel->setVolume(std::clamp(volume, 0.f, 1.f) * engine->m_sfxVolume);
            channel->setPaused(false);
        }
    }
};

// ---------------------------------------------------------------------------
// which inputs count, and how they look
// ---------------------------------------------------------------------------

static bool passesTypeFilter(InputEvent const& e, Config const& cfg) {
    if (e.down) return cfg.showPresses;
    return cfg.showReleases && e.holdMode;
}

// analyzed, within the frame range and not filtered out
static bool isCountable(InputEvent const& e, Config const& cfg) {
    if (!passesTypeFilter(e, cfg)) return false;
    auto s = shownWindow(e, cfg);
    return s.valid && !s.over && s.value >= static_cast<float>(cfg.minRange);
}

// ---------------------------------------------------------------------------
// circles in the level
// ---------------------------------------------------------------------------

class WindowOverlay : public CCNode {
protected:
    std::vector<CCNode*> m_nodes; // one per recorded input (nullptr = not drawn)
    bool m_always = false;

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("frame-window-overlay"_spr);
        return true;
    }

public:
    static WindowOverlay* create() {
        auto ret = new WindowOverlay();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    void rebuild(Config const& cfg, std::vector<InputEvent> const& run) {
        this->removeAllChildrenWithCleanup(true);
        m_nodes.assign(run.size(), nullptr);
        m_always = cfg.circlesAlways;
        if (!cfg.showCircles) return;

        for (size_t i = 0; i < run.size(); ++i) {
            auto const& e = run[i];
            if (!passesTypeFilter(e, cfg)) continue;

            std::string text;
            std::string rangeText;
            ccColor3B color;
            if (e.status == 1) {
                auto sw = shownWindow(e, cfg);
                if (sw.over) {
                    if (!cfg.showCapped) continue;
                    text = ">" + std::to_string(cfg.maxRange);
                    color = ccColor3B{110, 110, 110};
                } else {
                    if (sw.value < static_cast<float>(cfg.minRange)) continue;
                    text = formatWindow(sw.value);
                    if (sw.lo != sw.hi) rangeText = std::to_string(sw.lo) + "-" + std::to_string(sw.hi);
                    color = windowColor(sw.value, cfg.maxRange);
                }
            } else if (e.status == 2) {
                if (!cfg.showUnknown) continue;
                text = "?";
                color = ccColor3B{150, 150, 150};
            } else {
                continue;
            }

            auto node = CCNode::create();
            node->setPosition(CCPoint(e.x, e.y));

            auto draw = CCDrawNode::create();
            float fillAlpha = e.down ? 0.45f : 0.f; // releases are hollow rings
            draw->drawCircle(
                CCPoint(0.f, 0.f), cfg.circleSize, toColor4F(color, fillAlpha),
                1.5f, toColor4F(color, 1.f), 32
            );
            node->addChild(draw);

            auto label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
            label->setScale(cfg.circleLabelScale);
            label->setColor(color);
            float offset = cfg.circleSize + 3.f;
            if (cfg.labelsBeside) {
                // clicks: number on the left, releases: on the right
                label->setAnchorPoint(CCPoint(e.down ? 1.f : 0.f, 0.5f));
                label->setPosition(CCPoint(e.down ? -offset : offset, 0.f));
            } else {
                label->setPosition(CCPoint(0.f, e.down ? offset + 3.f : -offset - 3.f));
            }
            node->addChild(label);

            if (!rangeText.empty()) {
                // Ultra Precision range, small, under the number
                auto range = CCLabelBMFont::create(rangeText.c_str(), "bigFont.fnt");
                range->setScale(cfg.circleLabelScale * 0.6f);
                range->setColor(color);
                range->setAnchorPoint(label->getAnchorPoint());
                float lh = label->getContentSize().height * cfg.circleLabelScale;
                range->setPosition(label->getPosition() - CCPoint(0.f, lh * 0.75f));
                node->addChild(range);
            }

            node->setVisible(m_always);
            this->addChild(node);
            m_nodes[i] = node;
        }
    }

    // hide everything that hasn't been reached yet
    void hideAll() {
        if (m_always) return;
        for (auto node : m_nodes) {
            if (node) {
                node->stopAllActions();
                node->setScale(1.f);
                node->setVisible(false);
            }
        }
    }

    void reveal(size_t index, bool animate) {
        if (m_always || index >= m_nodes.size()) return;
        auto node = m_nodes[index];
        if (!node) return;
        node->setVisible(true);
        node->stopAllActions();
        if (animate) {
            node->setScale(0.2f);
            node->runAction(CCEaseBackOut::create(CCScaleTo::create(0.2f, 1.f)));
        } else {
            node->setScale(1.f);
        }
    }
};

// ---------------------------------------------------------------------------
// tally counter (like "3-4: 24")
// ---------------------------------------------------------------------------

class TallyCounter : public CCNode {
protected:
    std::vector<std::pair<int, int>> m_buckets;
    std::vector<int> m_counts;
    std::vector<CCLabelBMFont*> m_labels;
    CCLabelBMFont* m_totalLabel = nullptr;
    int m_total = 0;

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("frame-window-tally"_spr);
        return true;
    }

    static std::string bucketName(std::pair<int, int> const& b) {
        if (b.first == b.second) return std::to_string(b.first);
        return std::to_string(b.first) + "-" + std::to_string(b.second);
    }

    void setLine(size_t i) {
        std::string text = bucketName(m_buckets[i]) + ": " + std::to_string(m_counts[i]);
        m_labels[i]->setString(text.c_str());
    }

    void setTotal() {
        if (!m_totalLabel) return;
        std::string text = "Total: " + std::to_string(m_total);
        m_totalLabel->setString(text.c_str());
    }

public:
    static TallyCounter* create() {
        auto ret = new TallyCounter();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    void rebuild(Config const& cfg) {
        this->removeAllChildrenWithCleanup(true);
        m_labels.clear();
        m_totalLabel = nullptr;
        m_buckets = parseBuckets(cfg.buckets, cfg.minRange, cfg.maxRange);
        m_counts.assign(m_buckets.size(), 0);
        m_total = 0;

        auto win = CCDirector::get()->getWinSize();
        float x = cfg.counterRight ? win.width - 6.f : 6.f;
        float anchorX = cfg.counterRight ? 1.f : 0.f;
        float lineHeight = 34.f * cfg.counterScale;
        float y = win.height - 28.f;

        // easiest at the top, hardest (red) at the bottom
        m_labels.assign(m_buckets.size(), nullptr);
        for (size_t n = 0; n < m_buckets.size(); ++n) {
            size_t i = m_buckets.size() - 1 - n;
            auto label = CCLabelBMFont::create("", "bigFont.fnt");
            label->setAnchorPoint(CCPoint(anchorX, 1.f));
            label->setPosition(CCPoint(x, y));
            label->setScale(cfg.counterScale);
            label->setColor(windowColor(m_buckets[i].first, cfg.maxRange));
            this->addChild(label);
            m_labels[i] = label;
            setLine(i);
            y -= lineHeight;
        }
        if (cfg.showTotal) {
            m_totalLabel = CCLabelBMFont::create("", "bigFont.fnt");
            m_totalLabel->setAnchorPoint(CCPoint(anchorX, 1.f));
            m_totalLabel->setPosition(CCPoint(x, y - lineHeight * 0.2f));
            m_totalLabel->setScale(cfg.counterScale * 0.85f);
            this->addChild(m_totalLabel);
            setTotal();
        }
    }

    void reset() {
        for (size_t i = 0; i < m_counts.size(); ++i) {
            m_counts[i] = 0;
            setLine(i);
        }
        m_total = 0;
        setTotal();
    }

    // a bucket like 3-4 holds everything above 2 up to 4 (so 2.5 counts as 3-4)
    void add(float window) {
        for (size_t i = 0; i < m_buckets.size(); ++i) {
            if (window > static_cast<float>(m_buckets[i].first - 1) && window <= static_cast<float>(m_buckets[i].second)) {
                m_counts[i]++;
                setLine(i);
                break;
            }
        }
        m_total++;
        setTotal();
    }
};

// ---------------------------------------------------------------------------
// on-screen counter + driver for circles / tally / ding
// ---------------------------------------------------------------------------

class FrameCounterNode : public CCNode {
protected:
    CCLabelBMFont* m_label = nullptr;
    CCLabelBMFont* m_lastLabel = nullptr;
    TallyCounter* m_tally = nullptr;
    WindowOverlay* m_overlay = nullptr;
    Config m_config;
    std::string m_fontFile;
    std::string m_lastText;
    std::string m_overlaySig;
    std::string m_tallySig;
    int m_dataVersion = -1;
    float m_settingsTimer = 0.f;
    unsigned long long m_renderFrames = 0;
    std::optional<int> m_lastDeathTick;
    bool m_diedThisAttempt = false;

    // which inputs have been passed in the current attempt
    size_t m_passIdx = 0;
    int m_passTick = std::numeric_limits<int>::max();
    bool m_needRecount = true;

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("frame-counter"_spr);

        m_config = readConfig();
        m_fontFile = fontFile(m_config.font);
        m_label = CCLabelBMFont::create("", m_fontFile.c_str());
        this->addChild(m_label);

        m_lastLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_lastLabel->setVisible(false);
        this->addChild(m_lastLabel);

        m_tally = TallyCounter::create();
        this->addChild(m_tally);

        this->applyConfig();
        this->scheduleUpdate();
        return true;
    }

    void applyConfig() {
        auto win = CCDirector::get()->getWinSize();
        constexpr float margin = 4.f;

        CCPoint anchor = CCPoint(0.f, 0.f);
        CCPoint pos = CCPoint(margin, margin);
        CCTextAlignment align = kCCTextAlignmentLeft;

        if (m_config.position == "Top Left") {
            anchor = CCPoint(0.f, 1.f);
            pos = CCPoint(margin, win.height - margin);
        } else if (m_config.position == "Top Right") {
            anchor = CCPoint(1.f, 1.f);
            pos = CCPoint(win.width - margin, win.height - margin);
            align = kCCTextAlignmentRight;
        } else if (m_config.position == "Bottom Right") {
            anchor = CCPoint(1.f, 0.f);
            pos = CCPoint(win.width - margin, margin);
            align = kCCTextAlignmentRight;
        }

        std::string wanted = fontFile(m_config.font);
        if (wanted != m_fontFile) {
            m_label->setFntFile(wanted.c_str());
            m_fontFile = wanted;
        }

        m_label->setAnchorPoint(anchor);
        m_label->setPosition(pos);
        m_label->setAlignment(align);
        m_label->setScale(m_config.scale);
        m_label->setOpacity(m_config.opacity);
        m_label->setColor(m_config.color);

        // the "last timing" label goes on the opposite side of the tally
        bool lastRight = !m_config.counterRight;
        m_lastLabel->setAnchorPoint(CCPoint(lastRight ? 1.f : 0.f, 0.5f));
        m_lastLabel->setPosition(CCPoint(lastRight ? win.width - 8.f : 8.f, win.height / 2.f));
        m_lastLabel->setScale(m_config.lastScale);

        m_lastText.clear();
    }

    // rebuild circles / tally when results or settings change
    void refreshVisuals() {
        auto& fw = FW::get();
        std::string oSig = m_config.overlaySignature();
        std::string tSig = m_config.counterSignature();
        bool dataChanged = fw.resultsVersion != m_dataVersion;
        if (m_overlay && (dataChanged || oSig != m_overlaySig)) {
            m_overlay->rebuild(m_config, fw.run);
            m_needRecount = true;
        }
        if (dataChanged || tSig != m_tallySig) {
            m_tally->rebuild(m_config);
            m_needRecount = true;
        }
        m_overlaySig = oSig;
        m_tallySig = tSig;
        m_dataVersion = fw.resultsVersion;
    }

    void passInput(size_t index, bool live, int& dings) {
        auto& fw = FW::get();
        auto const& e = fw.run[index];
        if (m_overlay) m_overlay->reveal(index, live);
        if (!isCountable(e, m_config)) return;
        auto sw = shownWindow(e, m_config);
        float w = sw.value;
        m_tally->add(w);

        std::string text = formatWindow(w) + (w <= 1.f ? " frame" : " frames");
        if (sw.lo != sw.hi) text += " (" + std::to_string(sw.lo) + "-" + std::to_string(sw.hi) + ")";
        m_lastLabel->setString(text.c_str());
        m_lastLabel->setColor(windowColor(w, m_config.maxRange));

        bool active = !m_config.replayOnly || FW::get().replaying;
        if (live && active && m_config.ding && dings < 3) {
            dings++;
            Ding::get().play(w, m_config.maxRange, m_config.dingVolume);
        }
    }

    // inputs with tick < current tick have been processed ("passed")
    void updatePassed(PlayLayer* pl) {
        auto& fw = FW::get();
        int tick = currentTick(pl);
        int dings = 0;

        if (m_needRecount || tick < m_passTick) {
            // new attempt or practice respawn: recount silently
            m_needRecount = false;
            if (m_overlay) m_overlay->hideAll();
            m_tally->reset();
            m_lastLabel->setString("");
            m_passIdx = 0;
            while (m_passIdx < fw.run.size() && fw.run[m_passIdx].tick < tick) {
                passInput(m_passIdx, false, dings);
                ++m_passIdx;
            }
        } else {
            while (m_passIdx < fw.run.size() && fw.run[m_passIdx].tick < tick) {
                passInput(m_passIdx, true, dings);
                ++m_passIdx;
            }
        }
        m_passTick = tick;

        bool hasResults = false;
        for (auto const& e : fw.run) {
            if (e.status != 0) {
                hasResults = true;
                break;
            }
        }
        // by default nothing shows unless the recorded run is being replayed
        bool active = !m_config.replayOnly || fw.replaying;
        if (m_overlay) m_overlay->setVisible(active);
        m_tally->setVisible(active && m_config.showCounter && hasResults);
        m_lastLabel->setVisible(active && m_config.showLast && hasResults && m_passIdx > 0);
    }

public:
    static FrameCounterNode* create() {
        auto ret = new FrameCounterNode();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    void setOverlay(WindowOverlay* overlay) {
        m_overlay = overlay;
        m_dataVersion = -1;
        this->refreshVisuals();
    }

    void onReset() {
        m_renderFrames = 0;
        m_diedThisAttempt = false;
        m_needRecount = true;
    }

    void onDeath(int tick) {
        if (m_diedThisAttempt) return;
        m_diedThisAttempt = true;
        m_lastDeathTick = tick;
    }

    void update(float dt) override {
        auto pl = PlayLayer::get();
        if (!pl) return;
        auto& fw = FW::get();

        m_settingsTimer += dt;
        if (m_settingsTimer >= 0.5f) {
            m_settingsTimer = 0.f;
            m_config = readConfig();
            this->applyConfig();
        }
        this->refreshVisuals();

        if (fw.analyzing) {
            m_label->setVisible(true);
            m_lastLabel->setVisible(false);
            m_tally->setVisible(false);
            m_needRecount = true;
            char buf[160];
            size_t total = std::max<size_t>(1, fw.progressTotal);
            std::snprintf(
                buf, sizeof(buf), "%s\n%zu / %zu  (%d%%)\nPress Esc to cancel",
                fw.inUltra ? "Ultra Precision..." : "Analyzing frame windows...",
                fw.progressDone, fw.progressTotal,
                static_cast<int>(100.0 * static_cast<double>(fw.progressDone) / static_cast<double>(total))
            );
            std::string text = buf;
            if (text != m_lastText) {
                m_label->setString(text.c_str());
                m_lastText = text;
            }
            return;
        }

        this->updatePassed(pl);

        bool playerAlive = pl->m_player1 && !pl->m_player1->m_isDead;
        if (!pl->m_isPaused && playerAlive && !pl->m_hasCompletedLevel) {
            ++m_renderFrames;
        }

        bool anyLine = m_config.showTicks || m_config.showFrames ||
                       m_config.showTime || m_config.showDeath ||
                       fw.recording || fw.replaying;
        bool visible = m_config.enabled && anyLine &&
                       (!m_config.practiceOnly || pl->m_isPracticeMode);
        m_label->setVisible(visible);
        if (!visible) return;

        std::string text;
        auto addLine = [&](std::string const& line) {
            if (!text.empty()) text += m_config.singleLine ? "   " : "\n";
            text += line;
        };

        if (fw.recording) addLine("REC");
        if (fw.replaying) addLine("REPLAY");

        char buf[64];
        if (m_config.showTicks) {
            std::snprintf(buf, sizeof(buf), "Tick: %d", currentTick(pl));
            addLine(buf);
        }
        if (m_config.showFrames) {
            std::snprintf(buf, sizeof(buf), "Frame: %llu", m_renderFrames);
            addLine(buf);
        }
        if (m_config.showTime) {
            std::snprintf(buf, sizeof(buf), "Time: %.3fs", pl->m_gameState.m_levelTime);
            addLine(buf);
        }
        if (m_config.showDeath) {
            if (m_lastDeathTick) {
                std::snprintf(buf, sizeof(buf), "Died: %d", *m_lastDeathTick);
            } else {
                std::snprintf(buf, sizeof(buf), "Died: -");
            }
            addLine(buf);
        }

        if (text != m_lastText) {
            m_label->setString(text.c_str());
            m_lastText = text;
        }
    }
};

// ---------------------------------------------------------------------------
// hooks
// ---------------------------------------------------------------------------

static bool isCurrentPlayLayer(GJBaseGameLayer* layer) {
    auto pl = PlayLayer::get();
    return pl && static_cast<GJBaseGameLayer*>(pl) == layer;
}

class $modify(FWBaseLayer, GJBaseGameLayer) {
    void update(float dt) {
        auto& fw = FW::get();
        if (fw.analyzing && !fw.inSim && isCurrentPlayLayer(this)) {
            return; // the analysis drives the game itself
        }
        GJBaseGameLayer::update(dt);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (isCurrentPlayLayer(this)) {
            auto pl = PlayLayer::get();
            auto& fw = FW::get();
            int tick = fw.tickNow(pl);
            if (tick != fw.lastTick) {
                fw.lastTick = tick;
                fw.onNewTick(pl, tick);
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (isCurrentPlayLayer(this)) {
            auto& fw = FW::get();
            if (!fw.injecting) {
                // ignore your real input while a replay or analysis is running
                if (fw.analyzing || fw.replaying) return;
                if (fw.recording) fw.recordInput(PlayLayer::get(), down, button, isPlayer1);
            }
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

class $modify(FWPlayLayer, PlayLayer) {
    struct Fields {
        FrameCounterNode* counter = nullptr;
        WindowOverlay* overlay = nullptr;
    };

    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        auto& fw = FW::get();
        fw.abandon();
        fw.live.clear();
        fw.levelKey = FW::makeLevelKey(level);
        fw.load();

        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;

        readConfig();
        static bool warned = false;
        if (g_settingsOutdated && !warned) {
            warned = true;
            Notification::create(
                "Frame Counter: mod.json is out of date - upload the new mod.json and rebuild",
                NotificationIcon::Warning, 6.f
            )->show();
        }

        if (auto node = FrameCounterNode::create()) {
            this->addChild(node, 1000);
            m_fields->counter = node;
        }
        if (m_objectLayer) {
            if (auto overlay = WindowOverlay::create()) {
                m_objectLayer->addChild(overlay, 9999);
                m_fields->overlay = overlay;
                if (m_fields->counter) m_fields->counter->setOverlay(overlay);
            }
        }
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        auto& fw = FW::get();
        fw.lastTick = -1;
        if (fw.analyzing) return; // the analysis handles its own state

        int tick = currentTick(this);
        if (fw.recording) {
            // restarting (or respawning at a practice checkpoint) drops the
            // inputs that came after this point
            std::erase_if(fw.live, [tick](InputEvent const& e) { return e.tick >= tick; });
        }
        if (fw.replaying) fw.startReplayFrom(tick);
        if (m_fields->counter) m_fields->counter->onReset();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        auto& fw = FW::get();
        if (fw.analyzing && object != m_anticheatSpike) {
            fw.simDied = true; // note the death, but don't actually die
            return;
        }

        PlayLayer::destroyPlayer(player, object);

        if (object == m_anticheatSpike) return;
        if (player && player->m_isDead && m_fields->counter) {
            m_fields->counter->onDeath(currentTick(this));
        }
    }

    void levelComplete() {
        auto& fw = FW::get();
        if (fw.analyzing) {
            fw.simEnd = true;
            return;
        }
        if (fw.recording && !fw.live.empty()) {
            fw.run = fw.live;
            fw.recording = false;
            fw.resultsVersion++;
            fw.save();
            std::string msg = "Run recorded (" + std::to_string(fw.run.size()) +
                              " inputs). Open the pause menu and press Analyze.";
            Notification::create(msg, NotificationIcon::Success)->show();
        }
        PlayLayer::levelComplete();
    }

    void playEndAnimationToPos(CCPoint position) {
        auto& fw = FW::get();
        if (fw.analyzing) {
            fw.simEnd = true;
            return;
        }
        PlayLayer::playEndAnimationToPos(position);
    }

    void startMusic() {
        if (FW::get().analyzing) return;
        PlayLayer::startMusic();
    }

    void onQuit() {
        FW::get().abandon();
        PlayLayer::onQuit();
    }
};

class $modify(FWScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);

        auto& fw = FW::get();
        if (!fw.analyzing && !fw.pendingAnalyze) return;

        auto pl = PlayLayer::get();
        if (!pl) {
            fw.abandon();
            return;
        }
        if (fw.pendingAnalyze) {
            if (!pl->m_isPaused) fw.startAnalysis(pl);
            return;
        }
        fw.analysisFrame(pl);
    }
};

class $modify(FWStats, GameStatsManager) {
    void incrementStat(char const* key, int amount) {
        if (FW::get().analyzing) return;
        GameStatsManager::incrementStat(key, amount);
    }
};

class $modify(FWPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto& fw = FW::get();
        auto win = CCDirector::get()->getWinSize();

        auto menu = CCMenu::create();
        menu->setID("frame-window-menu"_spr);
        menu->setPosition(CCPoint(0.f, 0.f));
        this->addChild(menu, 100);

        auto addButton = [&](char const* text, SEL_MenuHandler callback, float y) {
            auto sprite = ButtonSprite::create(text, "bigFont.fnt", "GJ_button_04.png", 0.6f);
            sprite->setScale(0.55f);
            auto item = CCMenuItemSpriteExtra::create(sprite, this, callback);
            item->setPosition(CCPoint(60.f, y));
            menu->addChild(item);
        };

        float y = win.height / 2.f + 45.f;
        addButton(fw.recording ? "Rec: ON" : "Rec: OFF", menu_selector(FWPauseLayer::onFWRecord), y);
        addButton(fw.replaying ? "Replay: ON" : "Replay: OFF", menu_selector(FWPauseLayer::onFWReplay), y - 30.f);
        addButton("Analyze", menu_selector(FWPauseLayer::onFWAnalyze), y - 60.f);
        addButton("Clear Run", menu_selector(FWPauseLayer::onFWClear), y - 90.f);
    }

    void setButtonText(CCObject* sender, char const* text) {
        if (auto item = static_cast<CCMenuItemSpriteExtra*>(sender)) {
            if (auto sprite = static_cast<ButtonSprite*>(item->getNormalImage())) {
                sprite->setString(text);
            }
        }
    }

    void onFWRecord(CCObject* sender) {
        auto& fw = FW::get();
        fw.recording = !fw.recording;
        if (fw.recording) {
            fw.replaying = false;
            fw.injectList = nullptr;
            fw.live.clear();
            this->onRestartFull(nullptr);
            return;
        }
        this->setButtonText(sender, "Rec: OFF");
    }

    void onFWReplay(CCObject* sender) {
        auto& fw = FW::get();
        if (!fw.replaying && fw.run.empty()) {
            FLAlertLayer::create("Frame Windows", "No run recorded for this level yet. Turn on <cg>Rec</c> and beat the level first.", "OK")->show();
            return;
        }
        fw.replaying = !fw.replaying;
        if (fw.replaying) {
            fw.recording = false;
            this->onRestartFull(nullptr);
            return;
        }
        fw.injectList = nullptr;
        this->setButtonText(sender, "Replay: OFF");
    }

    void onFWAnalyze(CCObject*) {
        auto& fw = FW::get();
        if (fw.run.empty()) {
            FLAlertLayer::create("Frame Windows", "No run recorded for this level yet. Turn on <cg>Rec</c> and beat the level first.", "OK")->show();
            return;
        }
        fw.pendingAnalyze = true;
        this->onResume(nullptr);
    }

    void onFWClear(CCObject*) {
        auto& fw = FW::get();
        fw.replaying = false;
        fw.injectList = nullptr;
        fw.clearRun();
        Notification::create("Recorded run cleared", NotificationIcon::Info)->show();
    }
};
