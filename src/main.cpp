#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/LocalLevelManager.hpp>
#include <Geode/binding/GameLevelManager.hpp>

#include <random>
#include <vector>
#include <map>
#include <unordered_map>
#include <string>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <array>
#include <deque>
#include <filesystem>

using namespace geode::prelude;

// ============================================================================
// SMART GENERATE – FULL VERSION (single file)
// - Multi-mode high-quality procedural generation
// - Continuous learning from rated levels (network)
// - Feature extraction + Learning Store
// - FWC + Sync analysis
// - Full editor UI + Create menu button
// ============================================================================

// -------------------- Constants --------------------
static constexpr float GRID           = 30.f;
static constexpr float SECTION_LENGTH = 1650.f;
static constexpr int   MAX_SECTIONS   = 12;
static constexpr float LEARN_INTERVAL = 300.f; // 5 minutes
static constexpr int   LEVELS_PER_BATCH = 4;

// -------------------- Enums --------------------
enum class GameMode : int {
    Cube = 0, Ship, Ball, UFO, Wave, Robot, Spider, Swing, Count
};

enum class Diff : int {
    Auto = 0, Easy, Normal, Hard, Harder, Insane,
    EasyDemon, MediumDemon, HardDemon, InsaneDemon, ExtremeDemon, Count
};

enum class LengthCat : int {
    Tiny = 0, Short, Medium, Long, XL, Count
};

static const char* modeName(GameMode m) {
    static const char* n[] = {"Cube","Ship","Ball","UFO","Wave","Robot","Spider","Swing"};
    return n[static_cast<int>(m)];
}

static int modePortal(GameMode m) {
    static const int ids[] = {12, 13, 47, 111, 660, 745, 1331, 1933};
    return ids[static_cast<int>(m)];
}

static const char* diffName(Diff d) {
    static const char* n[] = {
        "Auto","Easy","Normal","Hard","Harder","Insane",
        "Easy Demon","Medium Demon","Hard Demon","Insane Demon","Extreme Demon"
    };
    return n[static_cast<int>(d)];
}

// -------------------- RNG helpers --------------------
static std::mt19937& rng() {
    static std::mt19937 r{std::random_device{}()};
    return r;
}
static float frand(float a, float b) {
    return std::uniform_real_distribution<float>(a, b)(rng());
}
static int irand(int a, int b) {
    return std::uniform_int_distribution<int>(a, b)(rng());
}
static bool chance(float p) { return frand(0.f, 1.f) < p; }

static float snap (float v) { return std::round(v / GRID) * GRID; }
static float snapX(float v) { return std::round(v / GRID) * GRID + GRID * 0.5f; }
static float snapY(float v) { return 15.f + std::round((v - 15.f) / GRID) * GRID; }

// -------------------- Data structures --------------------
struct GDObject {
    int id;
    float x, y;
};

struct DensityStats {
    double objectsPerSec = 8.0;
    double orbsPerSec    = 1.2;
    double portalsPerSec = 0.3;
    uint64_t samples     = 0;

    void add(double obj, double orbs, double portals) {
        double n = static_cast<double>(samples);
        objectsPerSec = (objectsPerSec * n + obj)     / (n + 1.0);
        orbsPerSec    = (orbsPerSec    * n + orbs)    / (n + 1.0);
        portalsPerSec = (portalsPerSec * n + portals) / (n + 1.0);
        ++samples;
    }
};

struct LevelFeatures {
    int id = 0;
    std::string name;
    int stars = 0;
    Diff difficulty = Diff::Normal;
    LengthCat length = LengthCat::Medium;
    int songID = 0;
    int totalObjects = 0;
    float duration = 30.f;
    DensityStats density;
    std::map<std::string, uint32_t> ngrams;
    std::map<std::pair<int,int>, uint32_t> modeTransitions;
    float dualRate = 0.f;
    float miniRate = 0.f;
};

// -------------------- Learning Store --------------------
struct LearningStore {
    uint64_t totalLevels = 0;
    uint64_t totalObjects = 0;

    std::map<int, DensityStats> byDiff;                          // Diff -> stats
    std::map<std::string, uint32_t> globalNgrams;
    std::map<std::pair<int,int>, uint32_t> modeTrans;            // mode -> mode
    std::map<int, std::map<std::string, uint32_t>> ngramsByDiff;

    static LearningStore& get() {
        static LearningStore s;
        return s;
    }

    std::filesystem::path path() const {
        return Mod::get()->getSaveDir() / "smart_full_store.json";
    }

    void load() {
        auto p = path();
        if (!std::filesystem::exists(p)) return;
        std::ifstream f(p);
        if (!f) return;
        std::string content((std::istreambuf_iterator<char>(f)), {});
        auto j = matjson::parse(content).unwrapOr(matjson::Value());
        totalLevels  = j["totalLevels"].asInt().unwrapOr(0);
        totalObjects = j["totalObjects"].asInt().unwrapOr(0);
        log::info("[Store] Loaded – {} levels, {} objects", totalLevels, totalObjects);
    }

    void save() {
        matjson::Value j;
        j["totalLevels"]  = static_cast<int64_t>(totalLevels);
        j["totalObjects"] = static_cast<int64_t>(totalObjects);

        // Densities
        matjson::Value dens = matjson::Value::object();
        for (auto& [k, s] : byDiff) {
            matjson::Value e;
            e["obj"]  = s.objectsPerSec;
            e["orbs"] = s.orbsPerSec;
            e["port"] = s.portalsPerSec;
            e["n"]    = static_cast<int64_t>(s.samples);
            dens[std::to_string(k)] = e;
        }
        j["densities"] = dens;

        // Global ngrams (limit size)
        matjson::Value ng = matjson::Value::object();
        int cnt = 0;
        for (auto& [seq, c] : globalNgrams) {
            if (++cnt > 300) break;
            ng[seq] = static_cast<int64_t>(c);
        }
        j["ngrams"] = ng;

        std::ofstream f(path());
        if (f) {
            f << j.dump();
            log::info("[Store] Saved");
        }
    }

    void learn(const LevelFeatures& feat) {
        totalLevels++;
        totalObjects += feat.totalObjects;

        int d = static_cast<int>(feat.difficulty);
        byDiff[d].add(feat.density.objectsPerSec,
                      feat.density.orbsPerSec,
                      feat.density.portalsPerSec);

        for (auto& [ng, c] : feat.ngrams) {
            globalNgrams[ng] += c;
            ngramsByDiff[d][ng] += c;
        }
        for (auto& [pair, c] : feat.modeTransitions) {
            modeTrans[pair] += c;
        }
    }

    DensityStats density(Diff d) const {
        auto it = byDiff.find(static_cast<int>(d));
        if (it != byDiff.end() && it->second.samples > 0) return it->second;
        return DensityStats{};
    }

    float confidence(Diff d) const {
        auto it = byDiff.find(static_cast<int>(d));
        if (it == byDiff.end()) return 0.f;
        return std::min(1.f, static_cast<float>(it->second.samples) / 35.f);
    }

    GameMode sampleNextMode(GameMode cur) const {
        std::vector<std::pair<GameMode, uint32_t>> cand;
        uint32_t total = 0;
        for (auto& [pair, c] : modeTrans) {
            if (pair.first == static_cast<int>(cur)) {
                cand.emplace_back(static_cast<GameMode>(pair.second), c);
                total += c;
            }
        }
        if (cand.empty() || total == 0)
            return static_cast<GameMode>(irand(0, static_cast<int>(GameMode::Count)-1));

        uint32_t r = irand(0, total - 1);
        uint32_t acc = 0;
        for (auto& [m, c] : cand) {
            acc += c;
            if (r < acc) return m;
        }
        return cand.back().first;
    }
};

// -------------------- Feature Extractor --------------------
static std::vector<std::string> splitStr(const std::string& s, char delim) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, delim))
        if (!item.empty()) out.push_back(item);
    return out;
}

static LevelFeatures extractFeatures(const std::string& levelString, int levelID, const std::string& name, int stars, int songID) {
    LevelFeatures feat;
    feat.id = levelID;
    feat.name = name;
    feat.stars = stars;
    feat.songID = songID;

    if (stars <= 0) feat.difficulty = Diff::Auto;
    else if (stars == 1) feat.difficulty = Diff::Easy;
    else if (stars == 2) feat.difficulty = Diff::Normal;
    else if (stars == 3) feat.difficulty = Diff::Hard;
    else if (stars == 4) feat.difficulty = Diff::Harder;
    else if (stars == 5) feat.difficulty = Diff::Insane;
    else if (stars == 6) feat.difficulty = Diff::EasyDemon;
    else if (stars == 7) feat.difficulty = Diff::MediumDemon;
    else if (stars == 8) feat.difficulty = Diff::HardDemon;
    else if (stars == 9) feat.difficulty = Diff::InsaneDemon;
    else feat.difficulty = Diff::ExtremeDemon;

    auto parts = splitStr(levelString, ';');
    if (parts.empty()) return feat;

    std::deque<std::string> recent;
    GameMode curMode = GameMode::Cube;
    int orbs = 0, portals = 0, duals = 0, minis = 0;
    float maxX = 0.f;

    for (size_t i = 1; i < parts.size(); ++i) {
        auto tokens = splitStr(parts[i], ',');
        std::map<std::string, std::string> obj;
        for (size_t k = 0; k + 1 < tokens.size(); k += 2)
            obj[tokens[k]] = tokens[k + 1];

        if (obj.empty()) continue;
        feat.totalObjects++;

        auto xIt = obj.find("2");
        if (xIt != obj.end()) {
            try { maxX = std::max(maxX, std::stof(xIt->second)); } catch (...) {}
        }

        int id = 0;
        try { id = std::stoi(obj["1"]); } catch (...) {}

        std::string ev = "other";
        if (id == 36 || id == 84 || id == 141 || id == 1022 || id == 1330 || id == 1333 || id == 1704 || id == 1751) {
            ev = "orb"; orbs++;
        } else if (id == 35 || id == 67 || id == 140 || id == 1332) {
            ev = "pad"; orbs++;
        } else if (id == 12 || id == 13 || id == 47 || id == 111 || id == 660 || id == 745 || id == 1331 || id == 1933) {
            ev = "mode";
            portals++;
            GameMode nm = GameMode::Cube;
            if (id == 13) nm = GameMode::Ship;
            else if (id == 47) nm = GameMode::Ball;
            else if (id == 111) nm = GameMode::UFO;
            else if (id == 660) nm = GameMode::Wave;
            else if (id == 745) nm = GameMode::Robot;
            else if (id == 1331) nm = GameMode::Spider;
            else if (id == 1933) nm = GameMode::Swing;
            if (nm != curMode) {
                feat.modeTransitions[{static_cast<int>(curMode), static_cast<int>(nm)}]++;
                curMode = nm;
            }
        } else if (id == 200 || id == 201 || id == 202 || id == 203 || id == 1334) {
            ev = "speed"; portals++;
        } else if (id == 101 || id == 99) {
            ev = "size"; minis++; portals++;
        } else if (id == 286 || id == 287) {
            ev = "dual"; duals++; portals++;
        } else if (id == 8) {
            ev = "spike";
        } else if (id == 1) {
            ev = "block";
        }

        recent.push_back(ev);
        if (recent.size() > 6) recent.pop_front();
        if (recent.size() >= 3) {
            std::string ng = recent[recent.size()-3] + "|" + recent[recent.size()-2] + "|" + recent[recent.size()-1];
            feat.ngrams[ng]++;
        }
    }

    feat.duration = std::max(8.f, maxX / 110.f);
    if (feat.duration < 18.f) feat.length = LengthCat::Tiny;
    else if (feat.duration < 35.f) feat.length = LengthCat::Short;
    else if (feat.duration < 70.f) feat.length = LengthCat::Medium;
    else if (feat.duration < 130.f) feat.length = LengthCat::Long;
    else feat.length = LengthCat::XL;

    if (feat.duration > 0.f) {
        feat.density.objectsPerSec = feat.totalObjects / feat.duration;
        feat.density.orbsPerSec    = orbs / feat.duration;
        feat.density.portalsPerSec = portals / feat.duration;
        feat.density.samples = 1;
    }
    if (feat.totalObjects > 0) {
        feat.dualRate = (float)duals / feat.totalObjects;
        feat.miniRate = (float)minis / feat.totalObjects;
    }
    return feat;
}

// -------------------- Network Client --------------------
struct OnlineMeta {
    int id = 0;
    std::string name;
    int stars = 0;
    int songID = 0;
    Diff difficulty = Diff::Normal;
    std::string levelString;
};

static Diff starsToDiff(int stars, bool demon, int demonDiff = 0) {
    if (stars <= 0) return Diff::Auto;
    if (!demon) {
        if (stars == 1) return Diff::Easy;
        if (stars == 2) return Diff::Normal;
        if (stars == 3) return Diff::Hard;
        if (stars == 4) return Diff::Harder;
        return Diff::Insane;
    }
    if (demonDiff <= 3) return Diff::EasyDemon;
    if (demonDiff == 4) return Diff::MediumDemon;
    if (demonDiff == 5) return Diff::HardDemon;
    if (demonDiff == 6) return Diff::InsaneDemon;
    return Diff::ExtremeDemon;
}

static void searchRated(int page, int type, std::function<void(std::vector<OnlineMeta> const&, bool)> cb) {
    auto req = web::WebRequest();
    req.bodyString(
        "gameVersion=22&binaryVersion=51&secret=Wmfd2893gb7"
        "&type=" + std::to_string(type) +
        "&str=&diff=-&len=-&page=" + std::to_string(page) +
        "&total=0&uncompleted=0&onlyCompleted=0&featured=0&original=0"
        "&twoPlayer=0&coins=0&epic=0&star=1"
    );
    req.header("User-Agent", "");
    req.header("Content-Type", "application/x-www-form-urlencoded");

    req.post("https://www.boomlings.com/database/getGJLevels21.php")
        .listen([cb](web::WebResponse* res) {
            std::vector<OnlineMeta> levels;
            if (!res || !res->ok()) { cb(levels, false); return; }
            auto text = res->string().unwrapOr("");
            if (text.empty() || text == "-1") { cb(levels, false); return; }

            auto parts = string::split(text, "#");
            if (parts.empty()) { cb(levels, false); return; }

            for (auto& raw : string::split(parts[0], "|")) {
                if (raw.empty()) continue;
                auto kv = string::split(raw, ":");
                std::map<std::string, std::string> f;
                for (size_t i = 0; i + 1 < kv.size(); i += 2) f[kv[i]] = kv[i+1];

                OnlineMeta m;
                if (f.count("1")) m.id = numFromString<int>(f["1"]).unwrapOr(0);
                if (f.count("2")) m.name = f["2"];
                if (f.count("18")) m.stars = numFromString<int>(f["18"]).unwrapOr(0);
                if (f.count("35")) m.songID = numFromString<int>(f["35"]).unwrapOr(0);
                bool demon = f.count("17") && f["17"] == "1";
                int dd = f.count("43") ? numFromString<int>(f["43"]).unwrapOr(0) : 0;
                m.difficulty = starsToDiff(m.stars, demon, dd);
                if (m.id > 0) levels.push_back(m);
            }
            cb(levels, true);
        });
}

static void downloadLevel(int levelID, std::function<void(OnlineMeta const&, bool)> cb) {
    auto req = web::WebRequest();
    req.bodyString(
        "gameVersion=22&binaryVersion=51&secret=Wmfd2893gb7"
        "&levelID=" + std::to_string(levelID) + "&extras=0"
    );
    req.header("User-Agent", "");
    req.header("Content-Type", "application/x-www-form-urlencoded");

    req.post("https://www.boomlings.com/database/downloadGJLevel22.php")
        .listen([cb, levelID](web::WebResponse* res) {
            OnlineMeta m;
            m.id = levelID;
            if (!res || !res->ok()) { cb(m, false); return; }
            auto text = res->string().unwrapOr("");
            if (text.empty() || text == "-1") { cb(m, false); return; }

            auto parts = string::split(text, "#");
            if (parts.empty()) { cb(m, false); return; }
            auto kv = string::split(parts[0], ":");
            std::map<std::string, std::string> f;
            for (size_t i = 0; i + 1 < kv.size(); i += 2) f[kv[i]] = kv[i+1];

            if (f.count("2")) m.name = f["2"];
            if (f.count("18")) m.stars = numFromString<int>(f["18"]).unwrapOr(0);
            if (f.count("35")) m.songID = numFromString<int>(f["35"]).unwrapOr(0);
            if (f.count("4")) m.levelString = f["4"];
            bool demon = f.count("17") && f["17"] == "1";
            m.difficulty = starsToDiff(m.stars, demon);
            cb(m, !m.levelString.empty());
        });
}

// -------------------- Learning Manager (background) --------------------
struct LearningManager {
    bool running = false;
    bool busy = false;
    float timer = 0.f;
    int page = 0;
    int learnedSession = 0;

    static LearningManager& get() {
        static LearningManager m;
        return m;
    }

    void start() {
        if (running) return;
        running = true;
        timer = 0.f;
        LearningStore::get().load();
        log::info("[Learn] Manager started");
    }

    void stop() {
        if (!running) return;
        running = false;
        LearningStore::get().save();
        log::info("[Learn] Stopped – {} levels this session", learnedSession);
    }

    void tick(float dt) {
        if (!running || busy) return;
        timer += dt;
        if (timer >= LEARN_INTERVAL) {
            timer = 0.f;
            startBatch();
        }
    }

    void startBatch() {
        busy = true;
        log::info("[Learn] Starting batch (page {})", page);

        searchRated(page, 2, [this](std::vector<OnlineMeta> const& levels, bool ok) {
            if (!ok || levels.empty()) {
                log::warn("[Learn] Search failed");
                busy = false;
                page = 0;
                return;
            }
            int n = std::min(LEVELS_PER_BATCH, (int)levels.size());
            int remaining = n;

            for (int i = 0; i < n; ++i) {
                auto meta = levels[i];
                downloadLevel(meta.id, [this, meta, &remaining](OnlineMeta const& dl, bool success) mutable {
                    if (success && !dl.levelString.empty()) {
                        auto feat = extractFeatures(dl.levelString, meta.id, meta.name, meta.stars, meta.songID);
                        feat.difficulty = meta.difficulty;
                        LearningStore::get().learn(feat);
                        learnedSession++;
                        log::info("[Learn] + {} (#{}) – {} objs – session {}",
                            meta.name, meta.id, feat.totalObjects, learnedSession);
                        if (learnedSession % 8 == 0)
                            LearningStore::get().save();
                    }
                    if (--remaining <= 0) busy = false;
                });
            }
            page = (page + 1) % 25;
        });
    }
};

// -------------------- Smart Generator --------------------
class SmartGenerator {
    std::vector<GDObject> objs;
    std::deque<std::string> recent;

    void add(int id, float x, float y) { objs.push_back({id, snapX(x), snapY(y)}); }
    void spike(float x, float y = 15.f) { add(8, x, y); }
    void block(float x, float y)        { add(1, x, y); }
    void orb  (float x, float y = 105.f){ add(36, x, y); }
    void pad  (float x, float y = 75.f) { add(35, x, y); }
    void portal(GameMode m, float x)    { add(modePortal(m), x, 105.f); }

    void pushEvent(const std::string& e) {
        recent.push_back(e);
        if (recent.size() > 5) recent.pop_front();
        if (recent.size() >= 3) {
            std::string ng = recent[recent.size()-3] + "|" +
                             recent[recent.size()-2] + "|" +
                             recent[recent.size()-1];
            LearningStore::get().globalNgrams[ng]++;
        }
    }

    float gapFor(GameMode m, float d, float prevW) {
        float minG = 110.f, maxG = 240.f;
        switch (m) {
            case GameMode::Cube:   minG=115.f-d*22.f; maxG=220.f-d*30.f; break;
            case GameMode::Ship:   minG=145.f-d*18.f; maxG=260.f-d*28.f; break;
            case GameMode::Ball:   minG=140.f-d*18.f; maxG=250.f-d*28.f; break;
            case GameMode::UFO:    minG=135.f-d*18.f; maxG=245.f-d*28.f; break;
            case GameMode::Wave:   minG=160.f-d*22.f; maxG=280.f-d*32.f; break;
            case GameMode::Robot:  minG=125.f-d*18.f; maxG=235.f-d*28.f; break;
            case GameMode::Spider: minG=145.f-d*18.f; maxG=255.f-d*28.f; break;
            case GameMode::Swing:  minG=150.f-d*20.f; maxG=265.f-d*30.f; break;
            default: break;
        }
        minG = std::max(90.f, std::max(minG, 85.f + prevW * 0.45f));
        maxG = std::max(minG + 30.f, maxG);
        return snap(frand(minG, maxG));
    }

    float patCube(float x, float d) {
        int t = irand(0, 6);
        if (t == 0) { spike(x); pushEvent("spike"); return 30.f; }
        if (t == 1) { spike(x); spike(x+30.f); pushEvent("spike"); return 60.f; }
        if (t == 2 && d > 0.35f) {
            spike(x); spike(x+30.f); spike(x+60.f); pushEvent("spike"); return 90.f;
        }
        if (t == 3) { spike(x); orb(x+90.f); pushEvent("orb"); return 120.f; }
        if (t == 4) { pad(x); spike(x+60.f); pushEvent("pad"); return 90.f; }
        if (t == 5) {
            block(x, 45.f); block(x+30.f, 75.f); spike(x+60.f, 105.f);
            pushEvent("block"); return 90.f;
        }
        // orb + pad combo
        orb(x); pad(x+60.f); spike(x+120.f); pushEvent("orb"); return 150.f;
    }

    float patShip(float x, float d) {
        block(x, 75.f);
        if (chance(0.55f)) block(x+60.f, 135.f);
        if (d > 0.45f && chance(0.4f)) spike(x+120.f);
        if (chance(0.3f)) orb(x+90.f, 165.f);
        pushEvent("block"); return 150.f;
    }

    float patBall(float x, float d) {
        spike(x);
        if (chance(0.5f)) block(x+90.f, 75.f);
        if (d > 0.5f && chance(0.35f)) spike(x+150.f);
        pushEvent("spike"); return 180.f;
    }

    float patUFO(float x, float d) {
        spike(x);
        if (chance(0.5f)) spike(x+60.f);
        if (d > 0.45f) block(x+120.f, 75.f);
        pushEvent("spike"); return 150.f;
    }

    float patWave(float x, float d) {
        block(x, 105.f);
        if (d > 0.35f) block(x+60.f, 165.f);
        if (chance(0.45f)) block(x+120.f, 75.f);
        if (chance(0.25f)) spike(x+180.f, 45.f);
        pushEvent("block"); return 180.f;
    }

    float patRobot(float x, float d) {
        spike(x);
        if (chance(0.5f)) block(x+60.f, 75.f);
        if (d > 0.5f && chance(0.35f)) spike(x+120.f);
        pushEvent("spike"); return 150.f;
    }

    float patSpider(float x, float d) {
        block(x, 75.f);
        if (chance(0.5f)) spike(x+90.f);
        if (d > 0.5f) block(x+150.f, 105.f);
        pushEvent("block"); return 180.f;
    }

    float patSwing(float x, float d) {
        block(x, 105.f);
        if (chance(0.5f)) block(x+60.f, 165.f);
        if (d > 0.4f) spike(x+120.f);
        pushEvent("block"); return 150.f;
    }

    float pattern(GameMode m, float x, float d) {
        switch (m) {
            case GameMode::Cube:   return patCube(x, d);
            case GameMode::Ship:   return patShip(x, d);
            case GameMode::Ball:   return patBall(x, d);
            case GameMode::UFO:    return patUFO(x, d);
            case GameMode::Wave:   return patWave(x, d);
            case GameMode::Robot:  return patRobot(x, d);
            case GameMode::Spider: return patSpider(x, d);
            case GameMode::Swing:  return patSwing(x, d);
            default: return 30.f;
        }
    }

    void section(GameMode m, float startX, float d) {
        float x = snap(startX + 100.f);
        float endX = startX + SECTION_LENGTH - 140.f;
        float prevW = 0.f;
        int safety = 0;
        while (safety++ < 120) {
            x = snap(x + gapFor(m, d, prevW));
            if (x + 200.f >= endX) break;
            float w = pattern(m, x, d);
            x = snap(x + w);
            prevW = w;
            if (chance(0.11f)) {
                x = snap(x + frand(50.f, 140.f));
                prevW = 0.f;
            }
        }
    }

public:
    std::vector<GDObject> generate(int sections, Diff target = Diff::Normal) {
        objs.clear();
        recent.clear();
        sections = std::clamp(sections, 2, MAX_SECTIONS);

        auto& store = LearningStore::get();
        auto dens = store.density(target);
        float densMul = dens.samples > 3 ? (float)(dens.objectsPerSec / 8.0) : 1.f;
        densMul = std::clamp(densMul, 0.6f, 1.6f);

        auto diffAt = [&](int i) {
            if (sections <= 1) return 0.3f;
            return 0.15f + (float)i / (sections-1) * 0.70f;
        };

        std::vector<GameMode> seq;
        GameMode cur = GameMode::Cube;
        for (int i = 0; i < sections; ++i) {
            seq.push_back(cur);
            if (chance(0.3f) || store.modeTrans.empty())
                cur = static_cast<GameMode>(irand(0, (int)GameMode::Count-1));
            else
                cur = store.sampleNextMode(cur);
        }

        constexpr float startX = 550.f;
        for (int i = 0; i < sections; ++i) {
            float sx = startX + i * SECTION_LENGTH;
            float d  = diffAt(i) * densMul;
            portal(seq[i], sx);
            if (i > 0) store.modeTrans[{(int)seq[i-1], (int)seq[i]}]++;
            section(seq[i], sx, std::clamp(d, 0.1f, 0.95f));
        }
        return objs;
    }
};

// ================================================================
// FWC + SYNC
// ================================================================
struct TimingAttempt {
    int clickFrame = -1, deathFrame = -1, survival = 0;
    float progressX = 0.f;
};

static std::vector<TimingAttempt> g_attempts;
static std::vector<float> g_syncScores, g_clickTimes, g_audioPeaks;
static int g_frame = 0, g_lastClickFrame = -1;
static int g_bestSurvival = -1, g_bestClickFrame = -1;
static float g_bestX = 0.f;
static float g_prevLevel = 0.f, g_prevPrevLevel = 0.f, g_prevMusic = 0.f, g_lastPeak = -10.f, g_lastMusic = 0.f;
static bool g_clickRec = false, g_alive = false, g_finished = false, g_session = false, g_metering = false;

static float musicTime() {
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng || !eng->m_backgroundMusicChannel) return g_lastMusic;
    unsigned int ms = 0;
    if (eng->m_backgroundMusicChannel->getPosition(&ms, FMOD_TIMEUNIT_MS) != FMOD_OK)
        return g_lastMusic;
    return g_lastMusic = ms / 1000.f;
}

static float audioLevel() {
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng) return 0.f;
    if (!g_metering) { eng->enableMetering(); g_metering = true; }
    float l = eng->getMeteringValue();
    return std::isfinite(l) ? std::max(0.f, l) : 0.f;
}

static void sampleAudio() {
    float lvl = audioLevel(), t = musicTime();
    bool peak = g_prevLevel > g_prevPrevLevel && g_prevLevel >= lvl
                && g_prevLevel > 0.015f && (g_prevMusic - g_lastPeak) > 0.18f;
    if (peak) { g_audioPeaks.push_back(g_prevMusic); g_lastPeak = g_prevMusic; }
    g_prevPrevLevel = g_prevLevel;
    g_prevLevel = lvl;
    g_prevMusic = t;
}

static float calcSyncScore() {
    if (g_clickTimes.size() < 3 || g_audioPeaks.size() < 3) return -1.f;
    constexpr float TOL = 0.14f;
    std::vector<bool> used(g_audioPeaks.size(), false);
    float timing = 0.f; int matched = 0;
    for (float ct : g_clickTimes) {
        float best = 999.f; int idx = -1;
        for (size_t i = 0; i < g_audioPeaks.size(); ++i) {
            if (used[i]) continue;
            float dist = std::abs(ct - g_audioPeaks[i]);
            if (dist < best) { best = dist; idx = (int)i; }
        }
        if (idx < 0 || best > TOL) continue;
        used[idx] = true; matched++;
        timing += 10.f * (1.f - best / TOL);
    }
    float tScore = timing / g_clickTimes.size();
    float cScore = 10.f * matched / g_audioPeaks.size();
    return std::round((tScore + cScore) * 5.f) / 10.f;
}

static void finishAttempt() {
    if (g_finished) return;
    g_finished = true;
    float s = calcSyncScore();
    if (s >= 0.f) { g_syncScores.push_back(s); log::info("[SYNC] {:.1f}/10", s); }
    g_clickTimes.clear(); g_audioPeaks.clear();
    g_prevLevel = g_prevPrevLevel = 0.f; g_lastPeak = -10.f;
}

static void saveAttempt(int deathFrame, float x) {
    if (!g_clickRec || g_lastClickFrame < 0) return;
    TimingAttempt a{g_lastClickFrame, deathFrame, std::max(0, deathFrame - g_lastClickFrame), x};
    g_attempts.push_back(a);
    if (a.survival > g_bestSurvival) g_bestSurvival = a.survival;
    if (a.progressX > g_bestX) { g_bestX = a.progressX; g_bestClickFrame = a.clickFrame; }
}

static void resetAttempt() {
    g_frame = 0; g_lastClickFrame = -1;
    g_clickRec = false; g_alive = true; g_finished = false;
    g_clickTimes.clear(); g_audioPeaks.clear();
    g_prevLevel = g_prevPrevLevel = 0.f; g_lastPeak = -10.f; g_lastMusic = 0.f;
}

static void resetAnalysis() {
    g_attempts.clear(); g_syncScores.clear();
    g_bestSurvival = -1; g_bestClickFrame = -1; g_bestX = 0.f;
    resetAttempt();
}

static std::string analysisReport() {
    float avg = -1.f;
    if (!g_syncScores.empty()) {
        float s = 0.f; for (float v : g_syncScores) s += v;
        avg = std::round(s / g_syncScores.size() * 10.f) / 10.f;
    }
    auto& store = LearningStore::get();
    return fmt::format(
        "### Sync\n- Moyenne : {}\n- Essais valides : {}\n\n"
        "### FWC\n- Essais : {}\n- Meilleure survie : {}\n"
        "- Meilleur clic : {}\n- Progression X : {:.0f}\n\n"
        "### Learning Store\n- Niveaux appris : {}\n- Objets vus : {}\n"
        "- Confiance (Normal) : {:.0f}%\n",
        avg < 0.f ? "insuffisant" : fmt::format("{:.1f}/10", avg),
        g_syncScores.size(),
        g_attempts.size(),
        g_bestSurvival >= 0 ? fmt::format("{} frames", g_bestSurvival) : "—",
        g_bestClickFrame >= 0 ? fmt::format("{} frames", g_bestClickFrame) : "—",
        g_bestX,
        store.totalLevels,
        store.totalObjects,
        store.confidence(Diff::Normal) * 100.f
    );
}

// ================================================================
// HOOKS
// ================================================================

// PlayLayer
class $modify(AIPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;
        g_session = true;
        resetAnalysis();
        auto menu = CCMenu::create();
        menu->setID("ai-analysis-menu");
        menu->setPosition({0.f, 0.f});
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("AI"), this,
            menu_selector(AIPlayLayer::onAnalysis)
        );
        auto ws = CCDirector::sharedDirector()->getWinSize();
        btn->setPosition({35.f, ws.height - 35.f});
        menu->addChild(btn);
        this->addChild(menu, 9999);
        return true;
    }
    void onAnalysis(CCObject*) {
        MDPopup::create("Smart Generate – Analyse", analysisReport(), "OK")->show();
    }
    void update(float dt) {
        PlayLayer::update(dt);
        if (!g_alive || !g_session) return;
        ++g_frame;
        sampleAudio();
    }
    void destroyPlayer(PlayerObject* player, GameObject* obj) {
        if (player == m_player1 && g_alive && g_session) {
            finishAttempt();
            g_alive = false;
            saveAttempt(g_frame, player ? player->getPositionX() : 0.f);
        }
        PlayLayer::destroyPlayer(player, obj);
    }
    void levelComplete() {
        if (g_session && g_alive) {
            finishAttempt();
            g_alive = false;
            saveAttempt(g_frame, m_player1 ? m_player1->getPositionX() : 0.f);
        }
        PlayLayer::levelComplete();
    }
    void resetLevel() {
        PlayLayer::resetLevel();
        resetAttempt();
    }
    void onQuit() {
        g_session = false; g_alive = false;
        LearningStore::get().save();
        PlayLayer::onQuit();
    }
};

// Input
class $modify(AIGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (down && button == 1 && isPlayer1 && g_session && g_alive) {
            g_lastClickFrame = g_frame;
            g_clickRec = true;
            g_clickTimes.push_back(musicTime());
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

// Editor
class $modify(SmartEditorUI, EditorUI) {
    void onGenerate(CCObject*) {
        auto* editor = m_editorLayer;
        if (!editor) return;
        int sections = 6;
        if (auto* mod = Mod::get())
            sections = static_cast<int>(mod->getSettingValue<int64_t>("sections"));

        SmartGenerator gen;
        auto objects = gen.generate(sections);

        int created = 0;
        for (auto const& o : objects)
            if (editor->createObject(o.id, CCPoint(o.x, o.y), false)) ++created;

        LearningStore::get().save();
        FLAlertLayer::create("Smart Generate",
            fmt::format("Généré !\nSections : {}\nObjets : {}\nAppris : {}",
                sections, created, LearningStore::get().totalLevels).c_str(),
            "OK")->show();
    }

    void onClearAndGenerate(CCObject*) {
        createQuickPopup("Confirmation",
            "Supprimer tous les objets puis générer ?",
            "Annuler", "Continuer",
            [this](auto, bool ok) {
                if (!ok) return;
                auto* editor = m_editorLayer;
                if (!editor) return;
                if (auto* arr = editor->getAllObjects()) {
                    std::vector<GameObject*> rm;
                    for (auto* o : CCArrayExt<GameObject*>(arr))
                        if (o) rm.push_back(o);
                    for (auto* o : rm) editor->removeObject(o, false);
                }
                onGenerate(nullptr);
            });
    }

    void onShowAnalysis(CCObject*) {
        MDPopup::create("Smart Generate – Analyse", analysisReport(), "OK")->show();
    }

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;
        auto* menu = CCMenu::create();
        menu->setID("smart-gen-menu");
        menu->setPosition({70.f, 90.f});

        auto* b1 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Generer"), this,
            menu_selector(SmartEditorUI::onGenerate));
        menu->addChild(b1);

        auto* b2 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear + Gen"), this,
            menu_selector(SmartEditorUI::onClearAndGenerate));
        b2->setPosition({0.f, -38.f});
        menu->addChild(b2);

        auto* b3 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Analyse"), this,
            menu_selector(SmartEditorUI::onShowAnalysis));
        b3->setPosition({0.f, -76.f});
        menu->addChild(b3);

        this->addChild(menu, 100);
        return true;
    }
};

// CreatorLayer button
class $modify(SmartCreatorLayer, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto ws = CCDirector::sharedDirector()->getWinSize();
        auto* menu = CCMenu::create();
        menu->setPosition({0, 0});
        menu->setID("smart-create-menu");
        auto* btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Smart Gen", "goldFont.fnt", "GJ_button_03.png", 0.85f),
            this,
            menu_selector(SmartCreatorLayer::onSmartGen)
        );
        btn->setPosition({ws.width - 75.f, ws.height - 40.f});
        menu->addChild(btn);
        this->addChild(menu, 100);
        return true;
    }
    void onSmartGen(CCObject*) {
        // Open editor empty then user can press Generer
        // Or directly show a quick generate dialog
        FLAlertLayer::create("Smart Generate",
            "Ouvre l'éditeur puis utilise le bouton Generer.\n"
            "L'apprentissage tourne en arrière-plan.",
            "OK")->show();
    }
};

// MenuLayer – start learning
class $modify(SmartMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        LearningManager::get().start();
        return true;
    }
    void onQuit(CCObject* sender) {
        LearningManager::get().stop();
        MenuLayer::onQuit(sender);
    }
};

// Scheduler tick
class $modify(SmartScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        LearningManager::get().tick(dt);
    }
};

// Boot
$on_mod(Loaded) {
    LearningStore::get().load();
    log::info("Smart Generate FULL loaded");
}
$on_mod(Unloaded) {
    LearningManager::get().stop();
}
