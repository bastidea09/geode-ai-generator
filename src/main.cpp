#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/ui/Popup.hpp>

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
#include <numeric>
#include <unordered_set>
#include <set>
#include <functional>
#include <memory>
#include <cstdint>
#include <limits>

using namespace geode::prelude;

// ============================================================================
// SMART GENERATE V2 (avec apprentissage par renforcement léger)
// ============================================================================

static constexpr float GRID = 30.f;
static constexpr float SECTION_LEN = 1400.f;
static constexpr int MAX_SECTIONS = 14;

enum class GameMode : int {
    Cube=0, Ship, Ball, UFO, Wave, Robot, Spider, Count
};

enum class Diff : int {
    Auto=0, Easy, Normal, Hard, Harder, Insane,
    EasyDemon, MediumDemon, HardDemon, InsaneDemon, ExtremeDemon, Count
};

enum class LengthCat : int {
    Tiny=0, Short, Medium, Long, XL, Count
};

enum class Act : int {
    Intro=0, Build, Drop, Break, Final, Count
};

static const char* modeName(GameMode m) {
    static const char* n[] = {
        "Cube","Ship","Ball","UFO","Wave","Robot","Spider"
    };
    return n[(int)m];
}

static int modePortalID(GameMode m) {
    static const int ids[] = {12,13,47,111,660,745,1331};
    return ids[(int)m];
}

static const char* diffName(Diff d) {
    static const char* n[] = {
        "Auto","Easy","Normal","Hard","Harder","Insane",
        "Easy Demon","Med Demon","Hard Demon","Insane Demon","Extreme Demon"
    };
    return n[(int)d];
}

static const char* lengthName(LengthCat l) {
    static const char* n[] = {"Tiny","Short","Medium","Long","XL"};
    return n[(int)l];
}

// -------------------- RNG --------------------

static std::mt19937& rng() {
    static std::mt19937 r{std::random_device{}()};
    return r;
}

static float frand(float a, float b) {
    return std::uniform_real_distribution<float>(a,b)(rng());
}

static int irand(int a, int b) {
    return std::uniform_int_distribution<int>(a,b)(rng());
}

static bool chance(float p) {
    return frand(0.f,1.f) < p;
}

static float snap(float v) {
    return std::round(v/GRID)*GRID;
}

static float snapX(float v) {
    return std::round(v/GRID)*GRID + GRID*0.5f;
}

static float snapY(float v) {
    return 15.f + std::round((v-15.f)/GRID)*GRID;
}

// -------------------- Generation Settings --------------------

struct GenSettings {
    Diff difficulty = Diff::Normal;
    LengthCat length = LengthCat::Medium;
    float density = 0.55f;
    float syncBias = 0.45f;

    bool allowDual = true;
    bool allowMini = true;
    bool allowDash = true;
    bool allowTeleport = true;

    std::array<bool,(int)GameMode::Count> modes{};
    int sections = 6;

    GenSettings() {
        modes.fill(true);
    }
};

// -------------------- Learning Store --------------------

struct DensityStats {
    double objectsPerSec = 8.0;
    double orbsPerSec = 1.3;
    double portalsPerSec = 0.35;
    uint64_t samples = 0;

    void add(double o, double orb, double p) {
        constexpr double alpha = 0.12;
        if (samples == 0) {
            objectsPerSec = o;
            orbsPerSec = orb;
            portalsPerSec = p;
        }
        else {
            objectsPerSec = objectsPerSec * (1.0 - alpha) + o * alpha;
            orbsPerSec = orbsPerSec * (1.0 - alpha) + orb * alpha;
            portalsPerSec = portalsPerSec * (1.0 - alpha) + p * alpha;
        }
        ++samples;
    }
};

struct LevelFeatures {
    int id = 0;
    std::string name;
    int stars = 0;
    int songID = 0;

    Diff difficulty = Diff::Normal;
    LengthCat length = LengthCat::Medium;

    int totalObjects = 0;
    float duration = 30.f;

    DensityStats density;

    std::map<std::string,uint32_t> ngrams;
    std::map<int,std::map<std::string,uint32_t>> ngramsByMode;
    std::map<std::pair<int,int>,uint32_t> modeTrans;

    float dualRate = 0.f;
    float miniRate = 0.f;
};

struct LearningStore {
    uint64_t totalLevels = 0;
    uint64_t totalObjects = 0;

    std::map<int,DensityStats> byDiff;
    std::map<std::string,uint32_t> globalNgrams;
    std::map<int,std::map<std::string,uint32_t>> ngramsByDiff;
    std::map<int,std::map<std::string,uint32_t>> ngramsByMode;
    std::map<std::pair<int,int>,uint32_t> modeTrans;
    std::set<int> trainedLevelIDs;

    static LearningStore& get() {
        static LearningStore s;
        return s;
    }

    std::string path() const {
        return (Mod::get()->getSaveDir() / "smart_v2_store.json").string();
    }

    void load() {
        auto p = std::filesystem::path(path());
        if (!std::filesystem::exists(p)) return;

        std::ifstream f(p);
        if (!f) return;

        std::string c((std::istreambuf_iterator<char>(f)),{});
        auto j = matjson::parse(c).unwrapOr(matjson::Value());

        totalLevels = std::max<int64_t>(0, j["totalLevels"].asInt().unwrapOr(0));
        totalObjects = std::max<int64_t>(0, j["totalObjects"].asInt().unwrapOr(0));

        if (j.contains("trainedIDs") && j["trainedIDs"].isObject()) {
            for (auto const& [key, value] : j["trainedIDs"]) {
                int id = numFromString<int>(key).unwrapOr(0);
                if (id > 0) trainedLevelIDs.insert(id);
            }
        }

        if (j.contains("ngrams") && j["ngrams"].isObject()) {
            for (auto const& [k,v] : j["ngrams"])
                globalNgrams[k] = (uint32_t)v.asInt().unwrapOr(0);
        }

        if (j.contains("densities") && j["densities"].isObject()) {
            for (auto const& [key, value] : j["densities"]) {
                int d = numFromString<int>(key).unwrapOr(-1);
                if (d < 0 || d >= (int)Diff::Count) continue;

                DensityStats st;
                st.objectsPerSec = value["obj"].asDouble().unwrapOr(8.0);
                st.orbsPerSec = value["orbs"].asDouble().unwrapOr(1.3);
                st.portalsPerSec = value["port"].asDouble().unwrapOr(0.35);
                st.samples = (uint64_t)value["n"].asInt().unwrapOr(0);
                byDiff[d] = st;
            }
        }

        if (j.contains("ngramsByDiff") && j["ngramsByDiff"].isObject()) {
            for (auto const& [key, group] : j["ngramsByDiff"]) {
                int d = numFromString<int>(key).unwrapOr(-1);
                if (d < 0 || d >= (int)Diff::Count || !group.isObject()) continue;
                for (auto const& [ng, value] : group)
                    ngramsByDiff[d][ng] = (uint32_t)value.asInt().unwrapOr(0);
            }
        }

        if (j.contains("ngramsByMode") && j["ngramsByMode"].isObject()) {
            for (auto const& [key, group] : j["ngramsByMode"]) {
                int m = numFromString<int>(key).unwrapOr(-1);
                if (m < 0 || m >= (int)GameMode::Count || !group.isObject()) continue;
                for (auto const& [ng, value] : group)
                    ngramsByMode[m][ng] = (uint32_t)value.asInt().unwrapOr(0);
            }
        }

        if (j.contains("modeTrans") && j["modeTrans"].isObject()) {
            for (auto const& [key, value] : j["modeTrans"]) {
                std::stringstream ss(key);
                int from = -1, to = -1;
                char comma = 0;
                if (!(ss >> from >> comma >> to) || comma != ',') continue;
                if (from >= 0 && from < (int)GameMode::Count &&
                    to >= 0 && to < (int)GameMode::Count) {
                    modeTrans[{from,to}] = (uint32_t)value.asInt().unwrapOr(0);
                }
            }
        }

        log::info("[Store] loaded {} levels, {} ngrams", totalLevels, globalNgrams.size());
    }

    void save() {
        matjson::Value j;
        j["totalLevels"] = (int64_t)totalLevels;
        j["totalObjects"] = (int64_t)totalObjects;

        matjson::Value dens = matjson::Value::object();
        for (auto& [k,s] : byDiff) {
            matjson::Value e;
            e["obj"] = s.objectsPerSec;
            e["orbs"] = s.orbsPerSec;
            e["port"] = s.portalsPerSec;
            e["n"] = (int64_t)s.samples;
            dens[std::to_string(k)] = e;
        }
        j["densities"] = dens;

        matjson::Value ng = matjson::Value::object();
        std::vector<std::pair<std::string,uint32_t>> ranked(globalNgrams.begin(), globalNgrams.end());
        std::sort(ranked.begin(), ranked.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
        for (size_t i = 0; i < ranked.size() && i < 400; ++i)
            ng[ranked[i].first] = (int64_t)ranked[i].second;
        j["ngrams"] = ng;

        matjson::Value ngd = matjson::Value::object();
        for (auto const& [d,group] : ngramsByDiff) {
            matjson::Value entry = matjson::Value::object();
            std::vector<std::pair<std::string,uint32_t>> sorted(group.begin(), group.end());
            std::sort(sorted.begin(), sorted.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
            for (size_t i = 0; i < sorted.size() && i < 250; ++i)
                entry[sorted[i].first] = (int64_t)sorted[i].second;
            ngd[std::to_string(d)] = entry;
        }
        j["ngramsByDiff"] = ngd;

        matjson::Value ngm = matjson::Value::object();
        for (auto const& [mode, group] : ngramsByMode) {
            matjson::Value entry = matjson::Value::object();
            std::vector<std::pair<std::string,uint32_t>> sorted(group.begin(), group.end());
            std::sort(sorted.begin(), sorted.end(), [](auto const& a, auto const& b) { return a.second > b.second; });
            for (size_t i = 0; i < sorted.size() && i < 250; ++i)
                entry[sorted[i].first] = (int64_t)sorted[i].second;
            ngm[std::to_string(mode)] = entry;
        }
        j["ngramsByMode"] = ngm;

        matjson::Value mt = matjson::Value::object();
        for (auto const& [p,count] : modeTrans) {
            mt[std::to_string(p.first) + "," + std::to_string(p.second)] = (int64_t)count;
        }
        j["modeTrans"] = mt;

        matjson::Value trained = matjson::Value::object();
        for (int id : trainedLevelIDs)
            trained[std::to_string(id)] = true;
        j["trainedIDs"] = trained;

        auto savePath = std::filesystem::path(path());
        auto tempPath = savePath; tempPath += ".tmp";
        auto backupPath = savePath; backupPath += ".bak";

        std::error_code ec;
        std::filesystem::create_directories(savePath.parent_path(), ec);
        if (ec) { log::warn("[Store] cannot create save directory: {}", ec.message()); return; }

        {
            std::ofstream f(tempPath, std::ios::binary | std::ios::trunc);
            if (!f) { log::warn("[Store] cannot open temporary save file"); return; }
            f << j.dump();
            f.flush();
            if (!f.good()) {
                log::warn("[Store] write failed; previous data kept");
                f.close();
                std::filesystem::remove(tempPath, ec);
                return;
            }
        }

        ec.clear();
        bool hadOld = std::filesystem::exists(savePath);
        if (hadOld) {
            std::filesystem::remove(backupPath, ec);
            ec.clear();
            std::filesystem::rename(savePath, backupPath, ec);
            if (ec) {
                log::warn("[Store] cannot protect previous save: {}", ec.message());
                std::filesystem::remove(tempPath, ec);
                return;
            }
        }

        ec.clear();
        std::filesystem::rename(tempPath, savePath, ec);
        if (ec) {
            log::warn("[Store] final rename failed: {}", ec.message());
            if (hadOld) {
                std::error_code restoreEC;
                std::filesystem::rename(backupPath, savePath, restoreEC);
            }
            std::filesystem::remove(tempPath, ec);
            return;
        }
        if (hadOld) std::filesystem::remove(backupPath, ec);
        log::info("[Store] saved safely");
    }

    void learn(const LevelFeatures& feat) {
        if (feat.id > 0 && !trainedLevelIDs.insert(feat.id).second) return;
        totalLevels++;
        totalObjects += (uint64_t)std::max(0, feat.totalObjects);

        int d = std::clamp((int)feat.difficulty, 0, (int)Diff::Count - 1);
        byDiff[d].add(feat.density.objectsPerSec, feat.density.orbsPerSec, feat.density.portalsPerSec);

        for (auto& [ng,c] : feat.ngrams) {
            globalNgrams[ng] += c;
            ngramsByDiff[d][ng] += c;
        }
        for (auto const& [mode, group] : feat.ngramsByMode)
            for (auto const& [ng, count] : group)
                ngramsByMode[mode][ng] += count;

        for (auto& [p,c] : feat.modeTrans)
            modeTrans[p] += c;
    }

    DensityStats density(Diff d) const {
        auto it = byDiff.find((int)d);
        if (it != byDiff.end() && it->second.samples > 0) return it->second;
        return {};
    }

    float confidence(Diff d) const {
        auto it = byDiff.find((int)d);
        if (it == byDiff.end()) return 0.f;
        return std::min(1.f,(float)it->second.samples/30.f);
    }

    std::string sampleNgram(Diff d, GameMode mode) const {
        std::map<std::string, uint64_t> weights;
        const double conf = (double)confidence(d);
        const uint64_t globalWeight = (uint64_t)std::round(1.0 + (1.0 - conf) * 2.0);
        const uint64_t diffWeight = (uint64_t)std::round(1.0 + conf * 2.0);
        constexpr uint64_t modeWeight = 3u;

        for (auto const& [seq, count] : globalNgrams)
            weights[seq] += (uint64_t)count * globalWeight;

        auto diffIt = ngramsByDiff.find((int)d);
        if (diffIt != ngramsByDiff.end())
            for (auto const& [seq, count] : diffIt->second)
                weights[seq] += (uint64_t)count * diffWeight;

        auto modeIt = ngramsByMode.find((int)mode);
        if (modeIt != ngramsByMode.end())
            for (auto const& [seq, count] : modeIt->second)
                weights[seq] += (uint64_t)count * modeWeight;

        uint64_t total = 0;
        for (auto const& [_, count] : weights) total += count;
        if (total == 0) return "";

        std::uniform_int_distribution<uint64_t> pick(0, total - 1);
        uint64_t target = pick(rng());
        uint64_t cumulative = 0;
        for (auto const& [seq, count] : weights) {
            cumulative += count;
            if (target < cumulative) return seq;
        }
        return weights.begin()->first;
    }

    GameMode sampleNextMode(GameMode cur, const std::array<bool,(int)GameMode::Count>& allowed) const {
        std::vector<std::pair<GameMode,uint64_t>> cand;
        uint64_t total = 0;

        for (auto& [pair,c] : modeTrans) {
            if (pair.first == (int)cur) {
                GameMode m = (GameMode)pair.second;
                if (allowed[(int)m]) {
                    cand.emplace_back(m,c);
                    total += c;
                }
            }
        }

        if (cand.empty() || total == 0) {
            std::vector<GameMode> ok;
            for (int i=0; i<(int)GameMode::Count; i++)
                if (allowed[i]) ok.push_back((GameMode)i);
            if (ok.empty()) return GameMode::Cube;
            return ok[irand(0,(int)ok.size()-1)];
        }

        std::uniform_int_distribution<uint64_t> pick(0, total - 1);
        uint64_t r = pick(rng());
        uint64_t acc = 0;
        for (auto& [m,c] : cand) {
            acc += c;
            if (r < acc) return m;
        }
        return cand.back().first;
    }
};

// -------------------- Feature Extractor --------------------

static std::vector<std::string> splitStr(const std::string& s, char d) {
    std::vector<std::string> o;
    std::stringstream ss(s);
    std::string it;
    while (std::getline(ss,it,d)) {
        if (!it.empty()) o.push_back(it);
    }
    return o;
}

static LevelFeatures extractFeatures(const std::string& ls, int id, const std::string& name, int stars, int song) {
    LevelFeatures f;
    f.id = id;
    f.name = name;
    f.stars = stars;
    f.songID = song;

    if (stars <= 0) f.difficulty = Diff::Auto;
    else if (stars == 1) f.difficulty = Diff::Easy;
    else if (stars == 2) f.difficulty = Diff::Normal;
    else if (stars == 3) f.difficulty = Diff::Hard;
    else if (stars == 4) f.difficulty = Diff::Harder;
    else if (stars == 5) f.difficulty = Diff::Insane;
    else if (stars == 6) f.difficulty = Diff::EasyDemon;
    else if (stars == 7) f.difficulty = Diff::MediumDemon;
    else if (stars == 8) f.difficulty = Diff::HardDemon;
    else if (stars == 9) f.difficulty = Diff::InsaneDemon;
    else f.difficulty = Diff::ExtremeDemon;

    auto parts = splitStr(ls,';');
    if (parts.empty()) return f;

    std::deque<std::string> recent;
    GameMode cur = GameMode::Cube;
    int orbs = 0, portals = 0, duals = 0, minis = 0;
    float maxX = 0.f;

    const size_t maxParsedObjects = 250000;
    size_t parsedObjects = 0;

    for (size_t i=1; i<parts.size() && parsedObjects < maxParsedObjects; ++i) {
        auto tok = splitStr(parts[i],',');
        std::map<std::string,std::string> obj;
        for (size_t k=0; k+1<tok.size(); k+=2)
            obj[tok[k]] = tok[k+1];

        if (obj.empty()) continue;
        ++parsedObjects;

        auto xit = obj.find("2");
        if (xit == obj.end()) continue;

        float objectX = 0.f;
        try { objectX = std::stof(xit->second); } catch (...) { continue; }
        if (!std::isfinite(objectX) || objectX < -10000.f || objectX > 10000000.f) continue;
        maxX = std::max(maxX, objectX);

        auto idIt = obj.find("1");
        if (idIt == obj.end()) continue;
        int oid = 0;
        try { oid = std::stoi(idIt->second); } catch (...) { continue; }
        ++f.totalObjects;

        float objectY = 0.f;
        auto yit = obj.find("3");
        if (yit != obj.end()) {
            try { objectY = std::stof(yit->second); } catch (...) {}
        }

        std::string heightCat = "mid";
        if (objectY < 75.f) heightCat = "low";
        else if (objectY > 150.f) heightCat = "high";

        std::string ev = "other";

        if (oid==36||oid==84||oid==141||oid==1022||oid==1330||oid==1333||oid==1704||oid==1751) {
            ev = "orb"; orbs++;
        }
        else if (oid==35||oid==67||oid==140||oid==1332) {
            ev = "pad"; orbs++;
        }
        else if (oid==12||oid==13||oid==47||oid==111||oid==660||oid==745||oid==1331) {
            ev = "mode"; portals++;
            GameMode nm = GameMode::Cube;
            if (oid==13) nm = GameMode::Ship;
            else if (oid==47) nm = GameMode::Ball;
            else if (oid==111) nm = GameMode::UFO;
            else if (oid==660) nm = GameMode::Wave;
            else if (oid==745) nm = GameMode::Robot;
            else if (oid==1331) nm = GameMode::Spider;
            if (nm != cur) {
                f.modeTrans[{(int)cur,(int)nm}]++;
                cur = nm;
            }
        }
        else if (oid==200||oid==201||oid==202||oid==203||oid==1334) {
            ev = "speed"; portals++;
        }
        else if (oid==101||oid==99) {
            ev = "size"; minis++; portals++;
        }
        else if (oid==286||oid==287) {
            ev = "dual"; duals++; portals++;
        }
        else if (oid==1594) {
            ev = "dash"; orbs++;
        }
        else if (oid==8) {
            ev = "spike_" + heightCat;
        }
        else if (oid==1) {
            ev = "block_" + heightCat;
        }

        if (ev != "other") {
            recent.push_back(ev);
            if (recent.size() > 5) recent.pop_front();

            // Filtrage spikes spam
            int consecutiveSpikes = 0;
            bool bad = false;
            for (const auto& e : recent) {
                if (e.find("spike") != std::string::npos) {
                    if (++consecutiveSpikes >= 3) { bad = true; break; }
                } else if (e == "orb" || e == "pad") {
                    consecutiveSpikes = 0;
                }
            }
            if (bad) continue;

            // Pondération
            float weight = 1.0f;
            bool hasInteractable = false;
            int spikeCount = 0;
            for (const auto& e : recent) {
                if (e == "orb" || e == "pad") hasInteractable = true;
                if (e.find("spike") != std::string::npos) spikeCount++;
            }
            if (hasInteractable) weight *= 1.4f;
            if (spikeCount >= 2) weight *= 0.6f;
            uint32_t w = (uint32_t)std::max(1.0f, weight);

            for (size_t n = 3; n <= 5 && n <= recent.size(); ++n) {
                std::string ng;
                for (size_t j = recent.size() - n; j < recent.size(); ++j) {
                    if (!ng.empty()) ng += "|";
                    ng += recent[j];
                }
                f.ngrams[ng] += w;
                f.ngramsByMode[(int)cur][ng] += w;
            }
        }
    }

    f.duration = std::max(8.f, maxX / 110.f);
    if (f.duration < 18.f) f.length = LengthCat::Tiny;
    else if (f.duration < 35.f) f.length = LengthCat::Short;
    else if (f.duration < 70.f) f.length = LengthCat::Medium;
    else if (f.duration < 130.f) f.length = LengthCat::Long;
    else f.length = LengthCat::XL;

    if (f.duration > 0.f) {
        f.density.objectsPerSec = f.totalObjects / f.duration;
        f.density.orbsPerSec = orbs / f.duration;
        f.density.portalsPerSec = portals / f.duration;
        f.density.samples = 1;
    }

    if (f.totalObjects > 0) {
        f.dualRate = (float)duals / f.totalObjects;
        f.miniRate = (float)minis / f.totalObjects;
    }

    return f;
}

// -------------------- Saved-level training --------------------

static std::string decodeLevelString(std::string raw) {
    if (raw.empty() || raw.size() > 16u * 1024u * 1024u) return {};
    if (raw.find(';') == std::string::npos) {
        auto decoded = cocos2d::ZipUtils::decompressString(raw, false, 11);
        if (!decoded.empty()) raw = std::move(decoded);
    }
    return raw.find(';') != std::string::npos ? raw : std::string{};
}

static int trainFromSavedLevels() {
    auto* manager = GameLevelManager::sharedState();
    if (!manager) {
        FLAlertLayer::create("Smart Generate", "Impossible d'accéder aux niveaux enregistrés.", "OK")->show();
        return 0;
    }

    std::unordered_set<int> seen;
    int learned = 0, skipped = 0;

    for (bool favorites : {false, true}) {
        auto* levels = manager->getSavedLevels(favorites, 0);
        if (!levels) continue;

        for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
            if (!level) { ++skipped; continue; }
            int id = level->m_levelID;
            if (id > 0 && (!seen.insert(id).second || LearningStore::get().trainedLevelIDs.count(id))) {
                ++skipped; continue;
            }

            std::string raw = decodeLevelString(std::string(level->m_levelString));
            if (raw.empty()) { ++skipped; continue; }

            auto feat = extractFeatures(raw, id, std::string(level->m_levelName), level->m_stars, level->m_audioTrack);
            if (feat.totalObjects < 20 || feat.duration < 8.f) { ++skipped; continue; }
            if (feat.stars <= 0) {
                feat.density.objectsPerSec *= 0.65;
                feat.density.orbsPerSec *= 0.65;
                feat.density.portalsPerSec *= 0.65;
            }

            LearningStore::get().learn(feat);
            ++learned;
        }
    }

    LearningStore::get().save();

    FLAlertLayer::create("Smart Generate – Apprentissage",
        fmt::format("Apprentissage depuis Saved terminé.\n\nNiveaux appris : {}\nNiveaux ignorés : {}\nTotal en mémoire : {}\nN-grammes : {}",
            learned, skipped, LearningStore::get().totalLevels, LearningStore::get().globalNgrams.size()).c_str(),
        "OK")->show();

    return learned;
}

// -------------------- Reinforcement helpers --------------------

struct RecentPattern {
    std::string ngram;
    float startX;
    float endX;
};

static std::vector<RecentPattern> g_recentPatterns;

static void reinforcePatterns(bool success, float clickX) {
    auto& store = LearningStore::get();
    float reward = success ? 1.12f : 0.88f;

    for (auto& p : g_recentPatterns) {
        if (clickX >= p.startX - 120.f && clickX <= p.endX + 250.f) {
            if (auto it = store.globalNgrams.find(p.ngram); it != store.globalNgrams.end())
                it->second = (uint32_t)std::max(1.0f, it->second * reward);
        }
    }

    g_recentPatterns.erase(
        std::remove_if(g_recentPatterns.begin(), g_recentPatterns.end(),
            [clickX](const RecentPattern& p) { return p.endX < clickX - 600.f; }),
        g_recentPatterns.end()
    );
}

// -------------------- Generator V2 --------------------

struct GDObject {
    int id;
    float x, y;
};

struct CursorState {
    float lastObstacleX = -10000.f;
    float lastObstacleY = 120.f;
    float minY = 55.f;
    float maxY = 225.f;
    float targetY = 120.f;
    float lastPatternEnd = -10000.f;
    int direction = 1;
    GameMode mode = GameMode::Cube;
};

class SmartGenerator {
    std::vector<GDObject> objs;
    std::deque<std::string> recent;
    GenSettings cfg;
    std::vector<float> peakTimes;
    float activeSectionEnd = std::numeric_limits<float>::max();
    CursorState cursor;
    static constexpr size_t MAX_GENERATED_OBJECTS = 18000;

    void add(int id, float x, float y) {
        if (objs.size() >= MAX_GENERATED_OBJECTS) return;
        if (!std::isfinite(x) || !std::isfinite(y) || x < 0.f || x >= activeSectionEnd - 8.f) return;

        if (id == 1 && (cursor.mode == GameMode::Ship || cursor.mode == GameMode::Wave || cursor.mode == GameMode::Spider)) {
            y = std::clamp(y, cursor.minY, cursor.maxY);
            if (x >= cursor.lastObstacleX && x - cursor.lastObstacleX < 360.f) {
                const float maxStep = cursor.mode == GameMode::Wave ? 75.f : 90.f;
                y = std::clamp(y, cursor.lastObstacleY - maxStep, cursor.lastObstacleY + maxStep);
            }
            cursor.lastObstacleX = x;
            cursor.lastObstacleY = y;
        }
        objs.push_back({id, snapX(x), snapY(y)});
    }

    void spike(float x, float y = 15.f) { add(8, x, y); }
    void block(float x, float y) { add(1, x, y); }
    void yorb(float x, float y = 105.f) { add(36, x, y); }
    void porb(float x, float y = 105.f) { add(84, x, y); }
    void rorb(float x, float y = 105.f) { add(141, x, y); }
    void borb(float x, float y = 105.f) { add(1022, x, y); }
    void gorb(float x, float y = 105.f) { add(1333, x, y); }
    void korb(float x, float y = 105.f) { add(1330, x, y); }
    void dash(float x, float y = 105.f) { add(1594, x, y); }
    void pad(float x, float y = 75.f) { add(35, x, y); }
    void portal(GameMode m, float x) { add(modePortalID(m), x, 105.f); }

    void speed(float x, int tier = 1) {
        static int ids[] = {200,201,202,203,1334};
        add(ids[std::clamp(tier,0,4)], x, 105.f);
    }

    void miniPortal(float x, bool enter = true) { add(enter ? 101 : 99, x, 105.f); }
    void dualPortal(float x, bool enter = true) { add(enter ? 286 : 287, x, 105.f); }
    void teleport(float x, float y = 105.f) { add(747, x, y); }

    void pushEv(const std::string& e) {
        if (e == "other") return;
        recent.push_back(e);
        if (recent.size() > 5) recent.pop_front();
    }

    bool nearPeak(float x, float levelStart, float levelEnd) {
        if (peakTimes.empty() || cfg.syncBias < 0.1f) return chance(0.12f);
        float t = (x - levelStart) / std::max(1.f, levelEnd - levelStart);
        for (float p : peakTimes)
            if (std::abs(t - p) < 0.04f) return true;
        return chance(0.08f);
    }

    float gap(GameMode m, float d, float prevW, bool onPeak) {
        float minG = 110.f, maxG = 240.f;
        switch (m) {
            case GameMode::Cube: minG=112.f-d*20.f; maxG=215.f-d*28.f; break;
            case GameMode::Ship: minG=140.f-d*16.f; maxG=255.f-d*26.f; break;
            case GameMode::Ball: minG=135.f-d*16.f; maxG=245.f-d*26.f; break;
            case GameMode::UFO:  minG=130.f-d*16.f; maxG=240.f-d*26.f; break;
            case GameMode::Wave: minG=155.f-d*20.f; maxG=275.f-d*30.f; break;
            case GameMode::Robot:minG=122.f-d*16.f; maxG=230.f-d*26.f; break;
            case GameMode::Spider:minG=140.f-d*16.f; maxG=250.f-d*26.f; break;
            default: break;
        }
        float densFactor = 1.f - cfg.density * 0.35f;
        minG *= densFactor; maxG *= densFactor;
        minG = std::max(85.f, std::max(minG, 80.f + prevW * 0.42f));
        maxG = std::max(minG + 25.f, maxG);
        if (onPeak) {
            float syncPull = std::clamp(cfg.syncBias, 0.f, 1.f) * 0.12f;
            minG *= (1.f - syncPull); maxG *= (1.f - syncPull);
            minG = std::max(70.f, minG);
            maxG = std::max(minG + 20.f, maxG);
        }
        return snap(frand(minG, maxG));
    }

    float tryNgram(const std::string& ng, float x, float d, bool onPeak) {
        auto parts = splitStr(ng, '|');
        if (parts.empty()) return 0.f;

        float cx = x, width = 0.f;
        for (auto& p : parts) {
            if (p.find("spike") != std::string::npos) {
                spike(cx); pushEv("spike"); cx += 30.f; width += 30.f;
            }
            else if (p == "orb") {
                if (onPeak && chance(0.4f)) korb(cx);
                else if (chance(0.25f)) gorb(cx);
                else if (chance(0.2f)) rorb(cx);
                else yorb(cx);
                pushEv("orb"); cx += 45.f; width += 45.f;
            }
            else if (p == "pad") { pad(cx); pushEv("pad"); cx += 40.f; width += 40.f; }
            else if (p.find("block") != std::string::npos) {
                block(cx, 75.f + irand(0,2)*30.f); pushEv("block"); cx += 40.f; width += 40.f;
            }
            else if (p == "dash" && cfg.allowDash) { dash(cx); pushEv("dash"); cx += 50.f; width += 50.f; }
            else if (p == "speed") { speed(cx, irand(1,3)); pushEv("speed"); cx += 40.f; width += 40.f; }
            else { cx += 30.f; width += 30.f; }
        }

        if (width >= 15.f) {
            g_recentPatterns.push_back({ng, x, x + width});
            if (g_recentPatterns.size() > 250)
                g_recentPatterns.erase(g_recentPatterns.begin());
        }
        return width;
    }

    float fallbackPattern(GameMode m, float x, float d, bool onPeak) {
        if (onPeak && chance(0.55f)) {
            if (cfg.allowDash && chance(0.35f)) { dash(x); pushEv("dash"); return 50.f; }
            if (chance(0.4f)) { korb(x); pushEv("orb"); return 45.f; }
            yorb(x); pushEv("orb"); return 45.f;
        }

        switch (m) {
            case GameMode::Cube: {
                int t = irand(0,7);
                if (t==0) { spike(x); pushEv("spike"); return 30.f; }
                if (t==1) { spike(x); spike(x+30.f); pushEv("spike"); return 60.f; }
                if (t==2 && d>0.35f) { spike(x); spike(x+30.f); spike(x+60.f); pushEv("spike"); return 90.f; }
                if (t==3) { spike(x); yorb(x+90.f); pushEv("orb"); return 120.f; }
                if (t==4) { pad(x); spike(x+60.f); pushEv("pad"); return 90.f; }
                if (t==5) { block(x,45.f); block(x+30.f,75.f); spike(x+60.f,105.f); pushEv("block"); return 90.f; }
                if (t==6 && cfg.allowDash) { dash(x); spike(x+70.f); pushEv("dash"); return 100.f; }
                yorb(x); pad(x+55.f); spike(x+110.f); pushEv("orb"); return 140.f;
            }
            case GameMode::Ship: {
                float low = (float)irand(45, 90), high = (float)irand(150, 210);
                block(x, low);
                if (chance(0.65f)) block(x+60.f, high);
                if (chance(0.30f)) block(x+120.f, low + 30.f);
                if (d>0.4f && chance(0.30f)) spike(x+150.f, 15.f);
                if (chance(0.25f)) yorb(x+90.f, (low+high)*0.5f);
                pushEv("block"); return 180.f;
            }
            case GameMode::Ball: {
                spike(x);
                if (chance(0.5f)) block(x+90.f,75.f);
                if (d>0.5f && chance(0.35f)) spike(x+150.f);
                pushEv("spike"); return 180.f;
            }
            case GameMode::UFO: {
                spike(x);
                if (chance(0.5f)) spike(x+60.f);
                if (d>0.4f) block(x+120.f,75.f);
                pushEv("spike"); return 150.f;
            }
            case GameMode::Wave: {
                float lower = (float)irand(45, 90), upper = (float)irand(150, 210);
                block(x, lower); block(x+60.f, upper);
                if (chance(0.65f)) block(x+120.f, lower + 15.f);
                if (chance(0.45f)) block(x+180.f, upper - 15.f);
                pushEv("block"); return 220.f;
            }
            case GameMode::Robot: {
                spike(x);
                if (chance(0.5f)) block(x+60.f,75.f);
                if (d>0.5f && chance(0.35f)) spike(x+120.f);
                pushEv("spike"); return 150.f;
            }
            case GameMode::Spider: {
                block(x,75.f);
                if (chance(0.5f)) spike(x+90.f);
                if (d>0.5f) block(x+150.f,105.f);
                pushEv("block"); return 180.f;
            }
            default: return 30.f;
        }
    }

    void fillSection(GameMode m, float startX, float endX, float d, Act act) {
        activeSectionEnd = endX;
        cursor.mode = m;
        cursor.lastObstacleX = -10000.f;
        cursor.lastObstacleY = 120.f;
        cursor.minY = (m == GameMode::Wave) ? 65.f : 55.f;
        cursor.maxY = (m == GameMode::Wave) ? 215.f : 225.f;

        float x = snap(startX + 80.f);
        float prevW = 0.f;
        int safety = 0;
        float levelStart = startX, levelEnd = endX;
        float densMul = 1.f;
        if (act==Act::Intro) densMul = 0.65f;
        if (act==Act::Build) densMul = 0.9f;
        if (act==Act::Drop) densMul = 1.25f;
        if (act==Act::Break) densMul = 0.55f;
        if (act==Act::Final) densMul = 1.15f;

        bool inMini = false, inDual = false;
        while (safety++ < 140) {
            bool predictedPeak = nearPeak(x, levelStart, levelEnd);
            float g = gap(m, d, prevW, predictedPeak) / densMul;
            x = snap(x + g);
            if (x + 220.f >= endX) break;

            bool onPeak = predictedPeak;
            float w = 0.f;

            if (chance(0.55f + LearningStore::get().confidence(cfg.difficulty) * 0.3f)) {
                std::string ng = LearningStore::get().sampleNgram(cfg.difficulty, m);
                if (!ng.empty()) w = tryNgram(ng, x, d, onPeak);
            }
            if (w < 15.f) w = fallbackPattern(m, x, d, onPeak);

            if (cfg.allowMini && act==Act::Drop && !inMini && chance(0.08f)) {
                miniPortal(x + w + 20.f, true); inMini = true; w += 50.f;
            }
            if (cfg.allowDual && act==Act::Final && !inDual && chance(0.07f)) {
                dualPortal(x + w + 20.f, true); inDual = true; w += 50.f;
            }
            if (cfg.allowTeleport && onPeak && chance(0.06f)) {
                teleport(x + w + 15.f); w += 40.f;
            }

            x = snap(x + w);
            prevW = w;
            if (chance(0.10f)) { x = snap(x + frand(40.f, 130.f)); prevW = 0.f; }
        }

        if (inMini) miniPortal(std::max(startX + 30.f, endX - 100.f), false);
        if (inDual) dualPortal(std::max(startX + 30.f, endX - 100.f), false);
    }

public:
    void setPeaks(const std::vector<float>& peaks) { peakTimes = peaks; }

    std::vector<GDObject> generate(const GenSettings& settings) {
        objs.clear(); recent.clear();
        cfg = settings;
        auto& store = LearningStore::get();

        int sections = std::clamp(cfg.sections, 2, MAX_SECTIONS);
        if (cfg.length == LengthCat::Tiny) sections = std::min(sections, 4);
        if (cfg.length == LengthCat::Short) sections = std::min(sections, 6);
        if (cfg.length == LengthCat::Long) sections = std::max(sections, 8);
        if (cfg.length == LengthCat::XL) sections = std::max(sections, 10);

        float baseDiff = 0.15f + (float)cfg.difficulty / ((float)Diff::Count - 1) * 0.75f;
        auto dens = store.density(cfg.difficulty);
        float densMul = dens.samples > 2 ? (float)(dens.objectsPerSec / 8.0) : 1.f;
        densMul = std::clamp(densMul * (0.7f + cfg.density * 0.7f), 0.5f, 1.8f);

        std::vector<Act> acts(sections, Act::Build);
        if (sections >= 3) {
            acts[0] = Act::Intro;
            acts[sections-1] = Act::Final;
            int dropAt = sections / 2;
            acts[dropAt] = Act::Drop;
            if (sections >= 5) acts[dropAt + 1] = Act::Break;
        }

        auto allowedModes = cfg.modes;
        if (!std::any_of(allowedModes.begin(), allowedModes.end(), [](bool e){ return e; }))
            allowedModes[(int)GameMode::Cube] = true;

        std::vector<GameMode> seq;
        GameMode cur = GameMode::Cube;
        for (int i = 0; i < (int)GameMode::Count; ++i)
            if (allowedModes[i]) { cur = (GameMode)i; break; }

        for (int i = 0; i < sections; ++i) {
            seq.push_back(cur);
            cur = store.sampleNextMode(cur, allowedModes);
        }

        constexpr float startX = 500.f;
        GameMode previousMode = GameMode::Cube;

        for (int i = 0; i < sections; ++i) {
            float sx = startX + i * SECTION_LEN;
            float ex = sx + SECTION_LEN;
            float d = std::clamp(baseDiff * densMul * (0.85f + 0.3f * (float)i / sections), 0.08f, 0.95f);
            activeSectionEnd = ex;
            if (seq[i] != previousMode) portal(seq[i], sx);
            previousMode = seq[i];
            fillSection(seq[i], sx, ex, d, acts[i]);
        }
        return objs;
    }
};

// -------------------- FWC + Sync + Reinforcement --------------------

struct TimingAttempt {
    int clickFrame = -1;
    int deathFrame = -1;
    int survival = 0;
    float clickX = 0.f;
    float progressX = 0.f;
    float unitsPerFrame = 3.f;
    int holdFrames = 1;
    bool successful = false;
    bool automated = false;
};

struct FWCKey {
    int spatialBucket = 0;
    int holdFrames = 1;
    bool operator<(FWCKey const& other) const {
        if (spatialBucket != other.spatialBucket) return spatialBucket < other.spatialBucket;
        return holdFrames < other.holdFrames;
    }
};

struct FWCWindow {
    int minFrame = 0, maxFrame = 0;
    int minTestFrame = 0, maxTestFrame = 0;
    int samples = 0, successes = 0, failures = 0;
    float zoneWidth = 60.f;
    int holdFrames = 1;
};

struct ClickRecord {
    int frame = -1;
    float x = 0.f;
    float unitsPerFrame = 3.f;
    int holdFrames = 1;
    bool automated = false;
};

struct PathStep { int frame = -1; int holdFrames = 1; };

struct SessionState {
    std::vector<TimingAttempt> attempts;
    std::vector<ClickRecord> clickHistory;
    std::map<FWCKey,FWCWindow> fwcWindows;
    std::vector<PathStep> pathPlan;
    size_t pathIndex = 0;
    int pathfinderAttempt = 0;
    bool pathfinderRunning = false;
    bool fwcRunning = false;
    int fwcNextFrame = 30;
    int fwcTrial = 0;
    int autoHoldRemaining = 0;
    bool autoInput = false;
    bool autoRelease = false;
    bool autoRestartPending = false;
    std::set<std::pair<FWCKey,int>> testedFrames;
    std::vector<float> syncScores;
    std::vector<float> clickTimes;
    std::vector<float> audioPeaks;
    int frame = 0;
    int lastClickFrame = -1;
    int bestSurvival = -1;
    int bestClickFrame = -1;
    float bestX = 0.f;
    float prevLevel = 0.f, prevPrevLevel = 0.f, prevMusic = 0.f;
    float lastPeak = -10.f, lastMusic = 0.f;
    float prevPlayerX = -1.f;
    float estimatedUnitsPerFrame = 3.f;
    float audioMean = 0.006f;
    bool clickRec = false, alive = false, finished = false, session = false, metering = false;
    bool autoGenerateOnNextEditor = false;
    int targetFrame = -1;
    std::string lastAttemptResult = "Aucun essai terminé";
};

static SessionState g_state;
static auto& g_attempts = g_state.attempts;
static auto& g_clickHistory = g_state.clickHistory;
static auto& g_fwcWindows = g_state.fwcWindows;
static auto& g_pathPlan = g_state.pathPlan;
static auto& g_pathIndex = g_state.pathIndex;
static auto& g_pathfinderAttempt = g_state.pathfinderAttempt;
static auto& g_pathfinderRunning = g_state.pathfinderRunning;
static auto& g_fwcRunning = g_state.fwcRunning;
static auto& g_fwcNextFrame = g_state.fwcNextFrame;
static auto& g_fwcTrial = g_state.fwcTrial;
static auto& g_autoHoldRemaining = g_state.autoHoldRemaining;
static auto& g_autoInput = g_state.autoInput;
static auto& g_autoRelease = g_state.autoRelease;
static auto& g_autoRestartPending = g_state.autoRestartPending;
static auto& g_testedFrames = g_state.testedFrames;
static auto& g_syncScores = g_state.syncScores;
static auto& g_clickTimes = g_state.clickTimes;
static auto& g_audioPeaks = g_state.audioPeaks;
static auto& g_frame = g_state.frame;
static auto& g_lastClickFrame = g_state.lastClickFrame;
static auto& g_bestSurvival = g_state.bestSurvival;
static auto& g_bestClickFrame = g_state.bestClickFrame;
static auto& g_bestX = g_state.bestX;
static auto& g_prevLevel = g_state.prevLevel;
static auto& g_prevPrevLevel = g_state.prevPrevLevel;
static auto& g_prevMusic = g_state.prevMusic;
static auto& g_lastPeak = g_state.lastPeak;
static auto& g_lastMusic = g_state.lastMusic;
static auto& g_prevPlayerX = g_state.prevPlayerX;
static auto& g_estimatedUnitsPerFrame = g_state.estimatedUnitsPerFrame;
static auto& g_audioMean = g_state.audioMean;
static auto& g_clickRec = g_state.clickRec;
static auto& g_alive = g_state.alive;
static auto& g_finished = g_state.finished;
static auto& g_session = g_state.session;
static auto& g_metering = g_state.metering;
static auto& g_autoGenerateOnNextEditor = g_state.autoGenerateOnNextEditor;
static auto& g_targetFrame = g_state.targetFrame;
static auto& g_lastAttemptResult = g_state.lastAttemptResult;

static float musicTime() {
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng) return g_lastMusic;
    int channel = eng->getMusicChannelID(0);
    if (channel <= 0) return g_lastMusic;
    int ms = eng->getMusicTimeMS(channel);
    return ms >= 0 ? (float)ms / 1000.f : g_lastMusic;
}

static float audioLevel() {
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng) return 0.f;
    if (!g_metering) { eng->enableMetering(); g_metering = true; }
    float l = eng->getMeteringValue();
    return std::isfinite(l) ? std::max(0.f, l) : 0.f;
}

static void sampleAudio() {
    float lvl = audioLevel();
    float t = musicTime();
    g_audioMean = g_audioMean * 0.97f + lvl * 0.03f;
    float adaptiveThreshold = std::max(0.008f, g_audioMean * 1.8f);
    bool peak = g_prevLevel > g_prevPrevLevel && g_prevLevel >= lvl &&
                g_prevLevel > adaptiveThreshold && (g_prevMusic - g_lastPeak) > 0.16f;
    if (peak) {
        g_audioPeaks.push_back(g_prevMusic);
        g_lastPeak = g_prevMusic;
    }
    g_prevPrevLevel = g_prevLevel;
    g_prevLevel = lvl;
    g_prevMusic = t;
}

static float calcSyncScore() {
    if (g_clickTimes.size() < 3 || g_audioPeaks.size() < 3) return -1.f;
    constexpr float TOL = 0.14f;
    std::vector<bool> used(g_audioPeaks.size(), false);
    float timing = 0.f;
    int matched = 0;
    for (float ct : g_clickTimes) {
        float best = TOL + 1.f;
        int idx = -1;
        for (size_t i = 0; i < g_audioPeaks.size(); ++i) {
            if (used[i]) continue;
            float dist = std::abs(ct - g_audioPeaks[i]);
            if (dist < best) { best = dist; idx = (int)i; }
        }
        if (idx >= 0 && best <= TOL) {
            used[(size_t)idx] = true;
            ++matched;
            timing += 10.f * (1.f - best / TOL);
        }
    }
    float clickScore = timing / (float)g_clickTimes.size();
    float peakScore = 10.f * (float)matched / (float)g_audioPeaks.size();
    return std::round(std::clamp((clickScore + peakScore) * 0.5f, 0.f, 10.f) * 10.f) / 10.f;
}

static void finishAttempt() {
    if (g_finished) return;
    g_finished = true;
    float s = calcSyncScore();
    if (s >= 0.f) {
        g_syncScores.push_back(s);
        log::info("[SYNC] {:.1f}/10", s);
    }
    g_clickTimes.clear();
    g_audioPeaks.clear();
    g_prevLevel = g_prevPrevLevel = 0.f;
    g_lastPeak = -10.f;
}

static int fwcBucket(float x, float unitsPerFrame = 3.f) {
    float width = std::clamp(unitsPerFrame * 20.f, 30.f, 120.f);
    return (int)std::floor(std::max(0.f, x) / width);
}

static void rebuildFWC() {
    g_fwcWindows.clear();
    for (auto const& a : g_attempts) {
        if (a.clickFrame < 0) continue;
        int spatialBucket = fwcBucket(a.clickX, a.unitsPerFrame);
        FWCKey key{spatialBucket, std::clamp(a.holdFrames, 1, 6)};
        auto& w = g_fwcWindows[key];
        if (w.samples == 0) {
            w.minTestFrame = w.maxTestFrame = a.clickFrame;
            w.zoneWidth = std::clamp(a.unitsPerFrame * 20.f, 30.f, 120.f);
            w.holdFrames = std::clamp(a.holdFrames, 1, 6);
        } else {
            w.minTestFrame = std::min(w.minTestFrame, a.clickFrame);
            w.maxTestFrame = std::max(w.maxTestFrame, a.clickFrame);
        }
        ++w.samples;
        if (a.successful) {
            if (w.successes == 0) w.minFrame = w.maxFrame = a.clickFrame;
            else {
                w.minFrame = std::min(w.minFrame, a.clickFrame);
                w.maxFrame = std::max(w.maxFrame, a.clickFrame);
            }
            ++w.successes;
        } else ++w.failures;
    }
}

static void saveAttempt(int df, float finalX) {
    if (g_clickHistory.empty()) return;
    auto const& click = g_clickHistory.back();
    int survival = std::max(0, df - click.frame);
    float progress = std::max(0.f, finalX - click.x);
    float speed = std::clamp(click.unitsPerFrame, 1.0f, 8.0f);
    int requiredSurvival = std::max(6, (int)std::ceil(36.f / speed));
    float requiredProgress = std::max(45.f, speed * 20.f);
    bool successful = survival >= requiredSurvival && progress >= requiredProgress;

    g_lastAttemptResult = fmt::format("{} : frame {}, appui {}f, survie {}f, progression {:.0f}",
        successful ? "SUCCÈS estimé" : "ÉCHEC estimé", click.frame, click.holdFrames, survival, progress);

    TimingAttempt a;
    a.clickFrame = click.frame; a.deathFrame = df; a.survival = survival;
    a.clickX = click.x; a.progressX = progress; a.unitsPerFrame = click.unitsPerFrame;
    a.holdFrames = click.holdFrames; a.successful = successful; a.automated = click.automated;
    g_attempts.push_back(a);

    log::info("[FWC] frame={} hold={} speed={:.2f} survival={} progress={:.1f} result={}",
        a.clickFrame, a.holdFrames, a.unitsPerFrame, a.survival, a.progressX, a.successful ? "success" : "fail");

    FWCKey testedKey{fwcBucket(a.clickX, a.unitsPerFrame), std::clamp(a.holdFrames, 1, 6)};
    g_testedFrames.insert({testedKey, a.clickFrame});

    if (survival > g_bestSurvival) g_bestSurvival = survival;
    if (progress > g_bestX) { g_bestX = progress; g_bestClickFrame = click.frame; }

    // Renforcement
    reinforcePatterns(successful, click.x);

    g_clickHistory.clear();
    rebuildFWC();
}

static void buildPathfinderPlan() {
    g_pathPlan.clear();
    g_pathIndex = 0;
    g_targetFrame = -1;

    FWCKey bestBucket{};
    bool foundBucket = false;
    float bestRate = -1.f;
    int bestSamples = 0;

    for (auto const& [bucket, w] : g_fwcWindows) {
        if (w.successes < 2 || w.samples < 3) continue;
        float rate = (float)w.successes / (float)w.samples;
        if (rate > bestRate || (rate == bestRate && w.successes > bestSamples)) {
            bestRate = rate; bestSamples = w.successes; bestBucket = bucket; foundBucket = true;
        }
    }
    if (!foundBucket) return;

    auto const& w = g_fwcWindows.at(bestBucket);
    int lo = w.minFrame, hi = w.maxFrame;
    int width = std::max(0, hi - lo);
    int center = lo + width / 2;

    std::vector<int> candidates;
    candidates.push_back(center); candidates.push_back(lo); candidates.push_back(hi);
    for (int off = 1; off <= width; ++off) {
        candidates.push_back(center - off);
        candidates.push_back(center + off);
    }

    for (int candidate : candidates) {
        if (candidate < lo || candidate > hi) continue;
        if (g_testedFrames.count({bestBucket, candidate})) continue;
        g_pathPlan.push_back({candidate, bestBucket.holdFrames});
        g_targetFrame = candidate;
        return;
    }
    g_targetFrame = -1;
}

static std::string fwcReport() {
    rebuildFWC();
    if (g_fwcWindows.empty())
        return "Pas encore de données. Joue plusieurs essais et effectue des clics aux endroits à analyser.\n\nLe FWC compare les résultats des clics ; il ne choisit pas le meilleur timing.";

    std::string out = "Résultats FWC observés\n\n";
    int shown = 0, totalSamples = 0, totalSuccesses = 0;
    for (auto const& [bucket, w] : g_fwcWindows) {
        totalSamples += w.samples; totalSuccesses += w.successes;
        if (w.samples == 0) continue;
        if (shown++ >= 12) { out += "...\n"; break; }
        if (w.successes > 0) {
            out += fmt::format("Zone X ~{:.0f} : appui {}f, frames gagnantes observées {}–{} ({} frames), {} réussite(s) / {} essai(s), plage testée {}–{}\n",
                bucket.spatialBucket * w.zoneWidth, bucket.holdFrames, w.minFrame, w.maxFrame,
                w.maxFrame - w.minFrame + 1, w.successes, w.samples, w.minTestFrame, w.maxTestFrame);
        } else {
            out += fmt::format("Zone X ~{:.0f} : appui {}f, aucune réussite ({}/{} essais), frames testées {}–{}\n",
                bucket.spatialBucket * w.zoneWidth, bucket.holdFrames, w.failures, w.samples, w.minTestFrame, w.maxTestFrame);
        }
    }
    out += fmt::format("\nBilan : {} réussite(s) sur {} clic(s) mesuré(s).\n", totalSuccesses, totalSamples);
    out += "Une plage gagnante est empirique : seules les frames réellement testées sont prises en compte.";
    return out;
}

static void resetAttempt() {
    g_frame = 0; g_lastClickFrame = -1; g_clickRec = false;
    g_alive = true; g_finished = false; g_clickHistory.clear();
    g_pathIndex = 0; g_autoRelease = false; g_autoInput = false;
    g_autoHoldRemaining = 0; g_autoRestartPending = false;
    g_targetFrame = g_fwcRunning ? g_fwcNextFrame : -1;
    g_prevPlayerX = -1.f;
    if (g_pathfinderRunning) buildPathfinderPlan();
    g_clickTimes.clear(); g_audioPeaks.clear();
    g_prevLevel = g_prevPrevLevel = 0.f; g_lastPeak = -10.f; g_lastMusic = 0.f;
}

static void resetAnalysis() {
    g_attempts.clear(); g_syncScores.clear(); g_clickHistory.clear();
    g_fwcWindows.clear(); g_pathPlan.clear(); g_pathfinderAttempt = 0;
    g_pathfinderRunning = false; g_fwcRunning = false; g_fwcNextFrame = 30;
    g_fwcTrial = 0; g_testedFrames.clear(); g_autoHoldRemaining = 0;
    g_autoInput = false; g_autoRelease = false; g_autoRestartPending = false;
    g_targetFrame = -1; g_lastAttemptResult = "Aucun essai terminé";
    g_bestSurvival = -1; g_bestClickFrame = -1; g_bestX = 0.f;
    g_estimatedUnitsPerFrame = 3.f; g_audioMean = 0.006f;
    resetAttempt();
}

static std::string analysisReport() {
    float avg = -1.f;
    if (!g_syncScores.empty()) {
        float s = 0.f;
        for (float v : g_syncScores) s += v;
        avg = std::round(s / g_syncScores.size() * 10.f) / 10.f;
    }
    auto& st = LearningStore::get();
    return fmt::format(
        "### Sync\n- Moyenne : {}\n- Essais valides : {}\n\n"
        "### FWC\n- Clics mesurés : {}\n- Zones analysées : {}\n- Meilleure survie : {}\n- Meilleur clic : {}\n- Progression après clic : {:.0f}\n\n"
        "### Learning\n- Niveaux : {}\n- Objets : {}\n- N-grammes : {}\n- Confiance Normal : {:.0f}%\n",
        avg < 0.f ? "insuffisant" : fmt::format("{:.1f}/10", avg),
        g_syncScores.size(), g_attempts.size(), g_fwcWindows.size(),
        g_bestSurvival >= 0 ? fmt::format("{}f", g_bestSurvival) : "—",
        g_bestClickFrame >= 0 ? fmt::format("{}f", g_bestClickFrame) : "—",
        g_bestX, st.totalLevels, st.totalObjects, st.globalNgrams.size(),
        st.confidence(Diff::Normal) * 100.f
    );
}

// -------------------- Settings Popup --------------------

class GenSettingsPopup : public geode::Popup {
protected:
    GenSettings m_cfg;
    std::function<void(GenSettings)> m_callback;
    CCLabelBMFont* m_diffLabel = nullptr;
    CCLabelBMFont* m_lenLabel = nullptr;
    CCLabelBMFont* m_secLabel = nullptr;
    Slider* m_densSlider = nullptr;
    Slider* m_syncSlider = nullptr;

    bool init(std::function<void(GenSettings)> cb) {
        if (!geode::Popup::init(360.f, 340.f)) return false;
        m_callback = std::move(cb);
        this->setTitle("SMART GENERATE V2");
        auto sz = m_mainLayer->getContentSize();

        auto addDivider = [this, sz](float y) {
            auto* line = CCLayerColor::create(ccColor4B{115, 145, 190, 110});
            line->setContentSize({sz.width - 34.f, 1.f});
            line->setPosition({17.f, y});
            m_mainLayer->addChild(line, 1);
        };
        auto addSectionLabel = [this](const char* title, float y) {
            auto* label = CCLabelBMFont::create(title, "goldFont.fnt");
            label->setScale(0.42f); label->setAnchorPoint({0.f, 0.5f});
            label->setPosition({20.f, y}); label->setColor({150, 210, 255});
            m_mainLayer->addChild(label, 2);
        };
        addSectionLabel("GENERATION", sz.height - 38.f);
        addDivider(139.f);
        addSectionLabel("GAME MODES", 124.f);
        addDivider(82.f);
        addSectionLabel("EXTRA OPTIONS", 69.f);

        float y = sz.height - 55.f;
        auto* dlab = CCLabelBMFont::create("Difficulty", "bigFont.fnt");
        dlab->setScale(0.35f); dlab->setPosition({70.f, y}); m_mainLayer->addChild(dlab);
        m_diffLabel = CCLabelBMFont::create(diffName(m_cfg.difficulty), "chatFont.fnt");
        m_diffLabel->setScale(0.6f); m_diffLabel->setPosition({200.f, y}); m_mainLayer->addChild(m_diffLabel);

        auto* dmenu = CCMenu::create(); dmenu->setPosition({0,0});
        auto* dprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") : ButtonSprite::create("<"),
            [this](CCObject*) {
                int v = std::max(0, (int)m_cfg.difficulty - 1);
                m_cfg.difficulty = (Diff)v;
                m_diffLabel->setString(diffName(m_cfg.difficulty));
            });
        dprev->setScale(0.4f); dprev->setPosition({140.f, y}); dmenu->addChild(dprev);
        auto* dnext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") : ButtonSprite::create(">"),
            [this](CCObject*) {
                int v = std::min((int)Diff::Count - 1, (int)m_cfg.difficulty + 1);
                m_cfg.difficulty = (Diff)v;
                m_diffLabel->setString(diffName(m_cfg.difficulty));
            });
        dnext->setScale(0.4f); dnext->setPosition({280.f, y}); dmenu->addChild(dnext);
        m_mainLayer->addChild(dmenu);

        y -= 32.f;
        auto* llab = CCLabelBMFont::create("Length", "bigFont.fnt");
        llab->setScale(0.35f); llab->setPosition({70.f, y}); m_mainLayer->addChild(llab);
        m_lenLabel = CCLabelBMFont::create(lengthName(m_cfg.length), "chatFont.fnt");
        m_lenLabel->setScale(0.6f); m_lenLabel->setPosition({200.f, y}); m_mainLayer->addChild(m_lenLabel);

        auto* lmenu = CCMenu::create(); lmenu->setPosition({0,0});
        auto* lprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") : ButtonSprite::create("<"),
            [this](CCObject*) {
                int v = std::max(0, (int)m_cfg.length - 1);
                m_cfg.length = (LengthCat)v;
                m_lenLabel->setString(lengthName(m_cfg.length));
            });
        lprev->setScale(0.4f); lprev->setPosition({140.f, y}); lmenu->addChild(lprev);
        auto* lnext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") : ButtonSprite::create(">"),
            [this](CCObject*) {
                int v = std::min((int)LengthCat::Count - 1, (int)m_cfg.length + 1);
                m_cfg.length = (LengthCat)v;
                m_lenLabel->setString(lengthName(m_cfg.length));
            });
        lnext->setScale(0.4f); lnext->setPosition({280.f, y}); lmenu->addChild(lnext);
        m_mainLayer->addChild(lmenu);

        y -= 36.f;
        auto* densL = CCLabelBMFont::create("Density", "bigFont.fnt");
        densL->setScale(0.32f); densL->setPosition({60.f, y}); m_mainLayer->addChild(densL);
        m_densSlider = Slider::create(this, nullptr, 0.55f);
        m_densSlider->setPosition({170.f, y}); m_densSlider->setValue(m_cfg.density);
        m_mainLayer->addChild(m_densSlider);

        y -= 28.f;
        auto* syncL = CCLabelBMFont::create("Sync bias", "bigFont.fnt");
        syncL->setScale(0.32f); syncL->setPosition({60.f, y}); m_mainLayer->addChild(syncL);
        m_syncSlider = Slider::create(this, nullptr, 0.55f);
        m_syncSlider->setPosition({170.f, y}); m_syncSlider->setValue(m_cfg.syncBias);
        m_mainLayer->addChild(m_syncSlider);

        y -= 30.f;
        auto* slab = CCLabelBMFont::create("Sections", "bigFont.fnt");
        slab->setScale(0.32f); slab->setPosition({60.f, y}); m_mainLayer->addChild(slab);
        m_secLabel = CCLabelBMFont::create(std::to_string(m_cfg.sections).c_str(), "chatFont.fnt");
        m_secLabel->setScale(0.55f); m_secLabel->setPosition({160.f, y}); m_mainLayer->addChild(m_secLabel);

        auto* smenu = CCMenu::create(); smenu->setPosition({0,0});
        auto* sprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png") : ButtonSprite::create("<"),
            [this](CCObject*) {
                m_cfg.sections = std::max(2, m_cfg.sections - 1);
                m_secLabel->setString(std::to_string(m_cfg.sections).c_str());
            });
        sprev->setScale(0.35f); sprev->setPosition({120.f, y}); smenu->addChild(sprev);
        auto* snext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") ? CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png") : ButtonSprite::create(">"),
            [this](CCObject*) {
                m_cfg.sections = std::min(MAX_SECTIONS, m_cfg.sections + 1);
                m_secLabel->setString(std::to_string(m_cfg.sections).c_str());
            });
        snext->setScale(0.35f); snext->setPosition({200.f, y}); smenu->addChild(snext);
        m_mainLayer->addChild(smenu);

        auto* modeMenu = CCMenu::create(); modeMenu->setPosition({0.f, 0.f});
        static const char* shortModes[] = {"C", "S", "B", "U", "W", "R", "Sp"};
        for (int i = 0; i < (int)GameMode::Count; ++i) {
            auto* label = CCLabelBMFont::create(
                fmt::format("{}:{}", shortModes[i], m_cfg.modes[i] ? "ON" : "OFF").c_str(), "chatFont.fnt");
            label->setScale(0.42f);
            label->setColor(m_cfg.modes[i] ? ccColor3B{120,255,140} : ccColor3B{180,180,180});
            auto* item = CCMenuItemExt::createSpriteExtra(label, [this, i, label](CCObject*) {
                m_cfg.modes[i] = !m_cfg.modes[i];
                label->setString(fmt::format("{}:{}", shortModes[i], m_cfg.modes[i] ? "ON" : "OFF").c_str());
                label->setColor(m_cfg.modes[i] ? ccColor3B{120,255,140} : ccColor3B{180,180,180});
            });
            item->setPosition({48.f + i * 40.f, 102.f});
            modeMenu->addChild(item);
        }
        m_mainLayer->addChild(modeMenu);

        auto* optionMenu = CCMenu::create(); optionMenu->setPosition({0.f, 0.f});
        auto addOption = [this, optionMenu](const char* title, bool* value, float x) {
            auto* label = CCLabelBMFont::create(
                fmt::format("{}:{}", title, *value ? "ON" : "OFF").c_str(), "chatFont.fnt");
            label->setScale(0.40f);
            auto* item = CCMenuItemExt::createSpriteExtra(label, [value, label, title](CCObject*) {
                *value = !*value;
                label->setString(fmt::format("{}:{}", title, *value ? "ON" : "OFF").c_str());
                label->setColor(*value ? ccColor3B{120,255,140} : ccColor3B{180,180,180});
            });
            item->setPosition({x, 54.f});
            optionMenu->addChild(item);
        };
        addOption("Dual", &m_cfg.allowDual, 55.f);
        addOption("Mini", &m_cfg.allowMini, 125.f);
        addOption("Dash", &m_cfg.allowDash, 195.f);
        addOption("TP", &m_cfg.allowTeleport, 265.f);
        m_mainLayer->addChild(optionMenu);

        auto* btnMenu = CCMenu::create(); btnMenu->setPosition({0,0});
        auto* genBtn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Generate", "goldFont.fnt", "GJ_button_01.png", 0.85f),
            [this](CCObject*) {
                if (m_densSlider) m_cfg.density = m_densSlider->getValue();
                if (m_syncSlider) m_cfg.syncBias = m_syncSlider->getValue();
                if (m_callback) m_callback(m_cfg);
                this->onClose(nullptr);
            });
        genBtn->setPosition({sz.width / 2, 14.f});
        btnMenu->addChild(genBtn);
        m_mainLayer->addChild(btnMenu);

        float conf = LearningStore::get().confidence(m_cfg.difficulty);
        auto* confL = CCLabelBMFont::create(
            fmt::format("Learned: {} levels | Confidence: {:.0f}%",
                LearningStore::get().totalLevels, conf * 100.f).c_str(), "chatFont.fnt");
        confL->setScale(0.36f); confL->setPosition({sz.width / 2, 32.f});
        confL->setColor({160,160,160});
        m_mainLayer->addChild(confL);

        return true;
    }

public:
    static GenSettingsPopup* create(std::function<void(GenSettings)> cb) {
        auto* ret = new GenSettingsPopup();
        if (ret && ret->init(std::move(cb))) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

// -------------------- Apply generation --------------------

static void applyGeneration(LevelEditorLayer* editor, const GenSettings& cfg) {
    if (!editor) return;
    SmartGenerator gen;
    if (!g_audioPeaks.empty()) {
        float maxT = 1.f;
        for (float t : g_audioPeaks) maxT = std::max(maxT, t);
        std::vector<float> norm;
        for (float t : g_audioPeaks) norm.push_back(t / maxT);
        gen.setPeaks(norm);
    }
    auto objects = gen.generate(cfg);
    int created = 0;
    for (auto const& o : objects)
        if (editor->createObject(o.id, CCPoint(o.x, o.y), false)) ++created;

    LearningStore::get().save();

    FLAlertLayer::create("Smart Generate V2",
        fmt::format("Génération terminée\n\nDiff : {}\nLongueur : {}\nSections : {}\nObjets créés : {}\nNiveaux appris : {}\nConfiance : {:.0f}%",
            diffName(cfg.difficulty), lengthName(cfg.length), cfg.sections, created,
            LearningStore::get().totalLevels, LearningStore::get().confidence(cfg.difficulty) * 100.f).c_str(),
        "OK")->show();
}

// -------------------- Learning data backup --------------------

static bool exportLearningStore() {
    auto& store = LearningStore::get();
    store.save();
    auto source = std::filesystem::path(store.path());
    auto target = Mod::get()->getSaveDir() / "smart_v2_store_export.json";
    std::error_code ec;
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) { log::warn("[Store] export failed: {}", ec.message()); return false; }
    return true;
}

static bool importLearningStore() {
    auto& store = LearningStore::get();
    auto source = Mod::get()->getSaveDir() / "smart_v2_store_import.json";
    auto target = std::filesystem::path(store.path());
    if (!std::filesystem::exists(source)) return false;
    std::error_code ec;
    auto size = std::filesystem::file_size(source, ec);
    if (ec || size == 0 || size > 32u * 1024u * 1024u) return false;
    {
        std::ifstream check(source, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(check)), {});
        auto parsed = matjson::parse(contents).unwrapOr(matjson::Value());
        if (!parsed.isObject()) return false;
    }
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) return false;
    store = LearningStore{};
    store.load();
    return true;
}

// -------------------- Hooks --------------------

class $modify(AIPlayLayer, PlayLayer) {
    CCLabelBMFont* m_aiStatusLabel = nullptr;

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        g_session = true;
        resetAnalysis();

        auto menu = CCMenu::create();
        menu->setID("ai-analysis-menu");
        menu->setPosition({0.f, 0.f});
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("AI"), this, menu_selector(AIPlayLayer::onAnalysis));
        auto ws = CCDirector::sharedDirector()->getWinSize();
        btn->setPosition({35.f, ws.height - 35.f});
        menu->addChild(btn);
        this->addChild(menu, 9999);

        m_aiStatusLabel = CCLabelBMFont::create("SMART AI | prêt", "chatFont.fnt");
        if (m_aiStatusLabel) {
            m_aiStatusLabel->setScale(0.42f);
            m_aiStatusLabel->setAnchorPoint({0.f, 1.f});
            m_aiStatusLabel->setPosition({12.f, ws.height - 62.f});
            m_aiStatusLabel->setColor({180, 225, 255});
            m_aiStatusLabel->setID("smart-ai-live-status");
            this->addChild(m_aiStatusLabel, 9999);
        }
        return true;
    }

    void onAnalysis(CCObject*) {
        FLAlertLayer::create("Smart Generate – Analyse", analysisReport().c_str(), "OK")->show();
    }

    void update(float dt) {
        PlayLayer::update(dt);
        if (!g_session) return;
        if (!g_alive) {
            if (m_aiStatusLabel) {
                std::string status = fmt::format("SMART AI | essai terminé\n{}", g_lastAttemptResult);
                m_aiStatusLabel->setString(status.c_str());
                m_aiStatusLabel->setColor({255, 205, 120});
            }
            return;
        }

        ++g_frame;
        sampleAudio();

        if (m_player1) {
            float px = m_player1->getPositionX();
            if (g_prevPlayerX >= 0.f) {
                float dx = std::abs(px - g_prevPlayerX);
                if (dx > 0.01f && dx < 40.f)
                    g_estimatedUnitsPerFrame = std::clamp(g_estimatedUnitsPerFrame * 0.85f + dx * 0.15f, 1.f, 8.f);
            }
            g_prevPlayerX = px;
        }

        if (g_autoRelease) {
            if (g_autoHoldRemaining > 0) --g_autoHoldRemaining;
            if (g_autoHoldRemaining <= 0) {
                g_autoInput = true;
                this->handleButton(false, 1, true);
                g_autoInput = false;
                g_autoRelease = false;
            }
        }

        if (g_fwcRunning && g_fwcTrial >= 250) {
            g_fwcRunning = false;
            g_autoRelease = false;
            g_autoHoldRemaining = 0;
            log::info("[FWC] arrêt automatique : limite de 250 essais atteinte");
        }

        if (g_fwcRunning && !g_clickRec && g_frame >= g_fwcNextFrame) {
            g_autoHoldRemaining = 1 + (g_fwcTrial % 3);
            g_autoInput = true;
            this->handleButton(true, 1, true);
            g_autoInput = false;
            g_autoRelease = true;
            ++g_fwcTrial;
        }

        if (g_pathfinderRunning) {
            if (g_pathPlan.empty()) buildPathfinderPlan();
            if (g_pathPlan.empty()) {
                g_pathfinderRunning = false;
                log::info("[Pathfinder] arrêt : toutes les frames candidates de la plage FWC ont été testées");
            }
            while (g_pathfinderRunning && g_pathIndex < g_pathPlan.size() &&
                   g_pathPlan[g_pathIndex].frame < g_frame)
                ++g_pathIndex;
            if (g_pathfinderRunning && g_pathIndex < g_pathPlan.size() &&
                g_frame == g_pathPlan[g_pathIndex].frame) {
                int hold = std::clamp(g_pathPlan[g_pathIndex].holdFrames, 1, 6);
                g_autoHoldRemaining = hold;
                g_autoInput = true;
                this->handleButton(true, 1, true);
                g_autoInput = false;
                g_autoRelease = true;
                ++g_pathIndex;
            }
        }

        if (m_aiStatusLabel && (g_frame % 6 == 0)) {
            std::string mode = g_fwcRunning ? "FWC" : (g_pathfinderRunning ? "PATHFINDER" : "ANALYSE");
            std::string target = g_targetFrame >= 0 ? fmt::format("cible {}f", g_targetFrame) : "aucune cible";
            std::string status = fmt::format("SMART AI | {} | frame {} | {}\n{}", mode, g_frame, target, g_lastAttemptResult);
            m_aiStatusLabel->setString(status.c_str());
            m_aiStatusLabel->setColor(g_fwcRunning || g_pathfinderRunning ? ccColor3B{130, 255, 155} : ccColor3B{180, 225, 255});
        }
    }

    void autoRestart(float) {
        if (!g_session || (!g_fwcRunning && !g_pathfinderRunning)) {
            g_autoRestartPending = false;
            return;
        }
        g_autoRestartPending = false;
        this->resetLevel();
    }

    void destroyPlayer(PlayerObject* player, GameObject* obj) {
        const bool firstPlayerDeath = player == m_player1 && g_alive && g_session;
        if (firstPlayerDeath) {
            finishAttempt();
            g_alive = false;
            saveAttempt(g_frame, player ? player->getPositionX() : 0.f);
            if (g_pathfinderRunning) ++g_pathfinderAttempt;
        }
        PlayLayer::destroyPlayer(player, obj);
        if (firstPlayerDeath && (g_fwcRunning || g_pathfinderRunning) && !g_autoRestartPending) {
            if (g_fwcRunning) g_fwcNextFrame = 30 + g_fwcTrial;
            g_targetFrame = g_fwcRunning ? g_fwcNextFrame : (!g_pathPlan.empty() ? g_pathPlan.front().frame : -1);
            g_autoRestartPending = true;
            this->scheduleOnce(schedule_selector(AIPlayLayer::autoRestart), 0.45f);
        }
    }

    void levelComplete() {
        if (g_session && g_alive) {
            finishAttempt();
            g_alive = false;
            saveAttempt(g_frame, m_player1 ? m_player1->getPositionX() : 0.f);
            g_pathfinderRunning = false;
            g_fwcRunning = false;
        }
        PlayLayer::levelComplete();
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        resetAttempt();
    }

    void onQuit() {
        g_session = false; g_alive = false;
        g_pathfinderRunning = false; g_fwcRunning = false;
        g_autoInput = false; g_autoRelease = false;
        LearningStore::get().save();
        PlayLayer::onQuit();
    }
};

class $modify(AIPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto ws = CCDirector::sharedDirector()->getWinSize();
        const float cx = ws.width * 0.5f;
        const float baseY = ws.height * 0.23f;

        auto* panel = CCLayerColor::create(ccColor4B{18, 25, 42, 205});
        panel->setContentSize({340.f, 132.f});
        panel->setPosition({cx - 170.f, ws.height * 0.075f});
        panel->setID("ai-tools-panel-background");
        this->addChild(panel, -1);

        auto* menu = CCMenu::create();
        menu->setID("ai-fwc-pathfinder-menu");
        menu->setPosition({0.f, 0.f});

        auto* heading = CCLabelBMFont::create("SMART AI TOOLS", "goldFont.fnt");
        heading->setScale(0.55f);
        heading->setPosition({cx, panel->getPositionY() + 113.f});
        heading->setColor({150, 215, 255});
        this->addChild(heading, 1001);

        std::string status = g_fwcRunning
            ? fmt::format("FWC actif  |  essai {}", g_fwcTrial + 1)
            : (g_pathfinderRunning
                ? fmt::format("Pathfinder actif  |  essai {}", g_pathfinderAttempt + 1)
                : "Prêt  |  sélectionne un outil");
        auto* statusLabel = CCLabelBMFont::create(status.c_str(), "chatFont.fnt");
        statusLabel->setScale(0.43f);
        statusLabel->setPosition({cx, panel->getPositionY() + 96.f});
        statusLabel->setColor(g_fwcRunning || g_pathfinderRunning ? ccColor3B{130, 255, 155} : ccColor3B{190, 200, 220});
        this->addChild(statusLabel, 1001);

        auto* fwc = CCMenuItemSpriteExtra::create(
            ButtonSprite::create(g_fwcRunning ? "Stop FWC" : "FWC Auto", "goldFont.fnt", "GJ_button_04.png", 0.72f),
            this, menu_selector(AIPauseLayer::onFWC));
        fwc->setPosition({cx - 83.f, baseY});
        fwc->setID("ai-fwc-toggle");
        menu->addChild(fwc);

        auto* path = CCMenuItemSpriteExtra::create(
            ButtonSprite::create(g_pathfinderRunning ? "Stop Pathfinder" : "Pathfinder", "goldFont.fnt", "GJ_button_05.png", 0.72f),
            this, menu_selector(AIPauseLayer::onPathfinder));
        path->setPosition({cx + 83.f, baseY});
        path->setID("ai-pathfinder-toggle");
        menu->addChild(path);

        auto* reset = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Reset stats", "goldFont.fnt", "GJ_button_02.png", 0.58f),
            this, menu_selector(AIPauseLayer::onResetStats));
        reset->setPosition({cx, ws.height * 0.16f});
        reset->setID("ai-reset-stats");
        menu->addChild(reset);

        auto* report = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("FWC report", "goldFont.fnt", "GJ_button_02.png", 0.48f),
            this, menu_selector(AIPauseLayer::onFWCReport));
        report->setPosition({cx - 104.f, ws.height * 0.105f});
        report->setID("ai-fwc-report");
        menu->addChild(report);

        auto* exportBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Export", "goldFont.fnt", "GJ_button_02.png", 0.48f),
            this, menu_selector(AIPauseLayer::onExport));
        exportBtn->setPosition({cx, ws.height * 0.105f});
        exportBtn->setID("ai-export-data");
        menu->addChild(exportBtn);

        auto* importBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Import", "goldFont.fnt", "GJ_button_02.png", 0.48f),
            this, menu_selector(AIPauseLayer::onImport));
        importBtn->setPosition({cx + 104.f, ws.height * 0.105f});
        importBtn->setID("ai-import-data");
        menu->addChild(importBtn);

        this->addChild(menu, 1002);
    }

    void onResetStats(CCObject*) {
        resetAnalysis();
        LearningStore::get().save();
        FLAlertLayer::create("Statistiques", "Les statistiques de la session FWC/Pathfinder/Sync ont été réinitialisées. Les données d'apprentissage des niveaux sont conservées.", "OK")->show();
    }

    void onFWCReport(CCObject*) {
        FLAlertLayer::create("FWC – Résultats", fwcReport().c_str(), "OK")->show();
    }

    void onExport(CCObject*) {
        bool ok = exportLearningStore();
        FLAlertLayer::create("Export JSON",
            ok ? "Export créé dans le dossier de sauvegarde du mod : smart_v2_store_export.json" : "Impossible de créer l'export JSON.",
            "OK")->show();
    }

    void onImport(CCObject*) {
        bool ok = importLearningStore();
        FLAlertLayer::create("Import JSON",
            ok ? "Données importées depuis smart_v2_store_import.json." : "Fichier introuvable. Place ton fichier JSON sous le nom smart_v2_store_import.json dans le dossier de sauvegarde du mod.",
            "OK")->show();
    }

    void onFWC(CCObject*) {
        if (g_fwcRunning) {
            g_fwcRunning = false;
            g_targetFrame = -1;
            if (g_autoRelease) g_autoHoldRemaining = 0;
            FLAlertLayer::create("FWC", "Campagne automatique arrêtée. Les mesures déjà obtenues sont conservées.", "OK")->show();
            return;
        }
        g_pathfinderRunning = false;
        g_fwcRunning = true;
        g_fwcNextFrame = std::max(30, g_frame + 1);
        g_targetFrame = g_fwcNextFrame;
        g_lastAttemptResult = "FWC : préparation du prochain essai";
        g_fwcTrial = 0;
        g_testedFrames.clear();
        g_attempts.clear();
        g_clickHistory.clear();
        g_fwcWindows.clear();
        g_bestSurvival = -1;
        g_bestClickFrame = -1;
        g_bestX = 0.f;
        g_estimatedUnitsPerFrame = 3.f;
        g_autoRestartPending = false;
        FLAlertLayer::create("FWC automatique activé",
            "La campagne va tester automatiquement des timings successifs, effectuer les clics et relancer le niveau après chaque mort. Ferme cette pause puis reprends le niveau. Le FWC s'arrêtera à la fin du niveau ou si tu rappuies sur FWC.",
            "OK")->show();
    }

    void onPathfinder(CCObject*) {
        if (g_pathfinderRunning) {
            g_pathfinderRunning = false;
            g_targetFrame = -1;
            g_pathPlan.clear();
            if (g_autoRelease) g_autoHoldRemaining = 0;
            FLAlertLayer::create("Pathfinder", "Recherche arrêtée.", "OK")->show();
            return;
        }
        g_fwcRunning = false;
        rebuildFWC();
        g_pathfinderAttempt = 0;
        buildPathfinderPlan();
        if (g_pathPlan.empty()) {
            FLAlertLayer::create("Pathfinder",
                "Pas assez de données FWC. Lance d'abord la campagne FWC automatique et laisse-la effectuer plusieurs essais.",
                "OK")->show();
            return;
        }
        g_pathfinderRunning = true;
        g_autoRestartPending = false;
        buildPathfinderPlan();
        FLAlertLayer::create("Pathfinder automatique activé",
            fmt::format("Premier clic prévu à la frame {} avec un appui de {} frame(s). Les essais et redémarrages seront automatiques après chaque mort. Ferme la pause puis reprends le niveau. Tu peux arrêter depuis le menu pause.",
                g_pathPlan.front().frame, g_pathPlan.front().holdFrames).c_str(),
            "OK")->show();
    }
};

class $modify(AIGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (down && button == 1 && isPlayer1 && g_session && g_alive) {
            g_lastClickFrame = g_frame;
            g_clickRec = true;
            float x = this->m_player1 ? this->m_player1->getPositionX() : 0.f;
            if (g_clickHistory.size() >= 128)
                g_clickHistory.erase(g_clickHistory.begin());
            const int recordedHold = g_autoInput ? std::clamp(g_autoHoldRemaining, 1, 6) : 1;
            g_clickHistory.push_back({g_frame, x, g_estimatedUnitsPerFrame, recordedHold, g_autoInput});
            if (!g_autoInput) {
                float t = musicTime();
                if (std::isfinite(t)) g_clickTimes.push_back(t);
            }
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

class $modify(SmartEditorUI, EditorUI) {
    void onAutoGenerate(float) {
        if (!m_editorLayer) {
            FLAlertLayer::create("Smart Generate V2", "Impossible de lancer la génération : éditeur introuvable.", "OK")->show();
            return;
        }
        GenSettings cfg;
        applyGeneration(m_editorLayer, cfg);
    }

    void openSettingsAndGenerate() {
        GenSettingsPopup::create([this](GenSettings cfg) {
            applyGeneration(m_editorLayer, cfg);
        })->show();
    }

    void onGenerate(CCObject*) { openSettingsAndGenerate(); }

    void onClearAndGenerate(CCObject*) {
        createQuickPopup("Confirmation",
            "Supprimer tous les objets puis ouvrir les paramètres de génération ?",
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
                openSettingsAndGenerate();
            });
    }

    void onShowAnalysis(CCObject*) {
        FLAlertLayer::create("Smart Generate – Analyse", analysisReport().c_str(), "OK")->show();
    }

    void onTrainSaved(CCObject*) { trainFromSavedLevels(); }

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        auto* panel = CCLayerColor::create(ccColor4B{18, 25, 42, 190});
        panel->setContentSize({150.f, 205.f});
        panel->setPosition({12.f, 22.f});
        panel->setID("smart-gen-panel-background");
        this->addChild(panel, -1);

        auto* title = CCLabelBMFont::create("SMART GEN", "goldFont.fnt");
        title->setScale(0.48f);
        title->setPosition({87.f, 208.f});
        title->setColor({150, 215, 255});
        this->addChild(title, 101);

        auto* menu = CCMenu::create();
        menu->setID("smart-gen-menu");
        menu->setPosition({87.f, 175.f});

        auto* b1 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Generate V2", "goldFont.fnt", "GJ_button_01.png", 0.72f),
            this, menu_selector(SmartEditorUI::onGenerate));
        menu->addChild(b1);

        auto* b2 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear + Gen", "goldFont.fnt", "GJ_button_04.png", 0.68f),
            this, menu_selector(SmartEditorUI::onClearAndGenerate));
        b2->setPosition({0.f, -40.f});
        menu->addChild(b2);

        auto* b3 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Analysis", "goldFont.fnt", "GJ_button_02.png", 0.68f),
            this, menu_selector(SmartEditorUI::onShowAnalysis));
        b3->setPosition({0.f, -80.f});
        menu->addChild(b3);

        auto* b4 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Train Saved", "goldFont.fnt", "GJ_button_05.png", 0.68f),
            this, menu_selector(SmartEditorUI::onTrainSaved));
        b4->setPosition({0.f, -120.f});
        menu->addChild(b4);

        this->addChild(menu, 100);

        if (g_autoGenerateOnNextEditor) {
            g_autoGenerateOnNextEditor = false;
            this->scheduleOnce(schedule_selector(SmartEditorUI::onAutoGenerate), 0.25f);
        }

        auto* hint = CCLabelBMFont::create("AI tools", "chatFont.fnt");
        hint->setScale(0.36f);
        hint->setPosition({87.f, 35.f});
        hint->setColor({165, 180, 205});
        this->addChild(hint, 101);

        return true;
    }
};

class $modify(SmartCreatorLayer, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto ws = CCDirector::sharedDirector()->getWinSize();
        auto* menu = CCMenu::create();
        menu->setPosition({0, 0});
        menu->setID("smart-create-menu");
        auto* btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Smart Gen", "goldFont.fnt", "GJ_button_03.png", 0.85f),
            this, menu_selector(SmartCreatorLayer::onSmartGen));
        btn->setPosition({ws.width - 75.f, ws.height - 40.f});
        menu->addChild(btn);
        this->addChild(menu, 100);
        return true;
    }

    void onSmartGen(CCObject* sender) {
        g_autoGenerateOnNextEditor = true;
        CreatorLayer::onMyLevels(sender);
    }
};

$on_mod(Loaded) {
    LearningStore::get().load();
    log::info("Smart Generate V2 loaded (with reinforcement)");
}
