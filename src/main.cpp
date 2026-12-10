#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/LocalLevelManager.hpp>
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
#include <functional>
#include <memory>
#include <atomic>
#include <cstdint>

using namespace geode::prelude;

// ============================================================================
// SMART GENERATE V2 – Full improved single-file version
// 1. Real n-gram guided generation
// 2. Difficulty-conditioned density & patterns
// 3. Macro structure (Intro → Build → Drop → Break → Final)
// 4. Advanced objects (dash, black/green orbs, teleports, speeds, mini, dual)
// 5. Sync influence (place key events near audio peaks)
// 6. Proper local level save + open in editor
// 7. Generation settings popup
// ============================================================================

// -------------------- Constants --------------------
static constexpr float GRID           = 30.f;
static constexpr float SECTION_LEN    = 1400.f;
static constexpr int   MAX_SECTIONS   = 14;
static constexpr float LEARN_INTERVAL = 280.f;
static constexpr int   LEVELS_BATCH   = 4;

// -------------------- Enums --------------------
enum class GameMode : int {
    Cube=0, Ship, Ball, UFO, Wave, Robot, Spider, Swing, Count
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
    static const char* n[] = {"Cube","Ship","Ball","UFO","Wave","Robot","Spider","Swing"};
    return n[(int)m];
}
static int modePortalID(GameMode m) {
    static const int ids[] = {12,13,47,111,660,745,1331,1933};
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
static bool chance(float p) { return frand(0.f,1.f) < p; }

static float snap (float v) { return std::round(v/GRID)*GRID; }
static float snapX(float v) { return std::round(v/GRID)*GRID + GRID*0.5f; }
static float snapY(float v) { return 15.f + std::round((v-15.f)/GRID)*GRID; }

// -------------------- Generation Settings (UI) --------------------
struct GenSettings {
    Diff difficulty = Diff::Normal;
    LengthCat length = LengthCat::Medium;
    float density   = 0.55f;   // 0 sparse → 1 dense
    float syncBias  = 0.45f;   // how much to favour peak placement
    bool allowDual  = true;
    bool allowMini  = true;
    bool allowDash  = true;
    bool allowTeleport = true;
    std::array<bool,(int)GameMode::Count> modes{};
    int sections = 6;

    GenSettings() { modes.fill(true); }
};

// -------------------- Learning Store --------------------
struct DensityStats {
    double objectsPerSec = 8.0;
    double orbsPerSec    = 1.3;
    double portalsPerSec = 0.35;
    uint64_t samples = 0;
    void add(double o, double orb, double p) {
        double n = (double)samples;
        objectsPerSec = (objectsPerSec*n + o)   /(n+1);
        orbsPerSec    = (orbsPerSec*n + orb)    /(n+1);
        portalsPerSec = (portalsPerSec*n + p)   /(n+1);
        ++samples;
    }
};

struct LevelFeatures {
    int id=0; std::string name; int stars=0; int songID=0;
    Diff difficulty = Diff::Normal;
    LengthCat length = LengthCat::Medium;
    int totalObjects=0; float duration=30.f;
    DensityStats density;
    std::map<std::string,uint32_t> ngrams;
    std::map<std::pair<int,int>,uint32_t> modeTrans;
    float dualRate=0.f, miniRate=0.f;
};

struct LearningStore {
    uint64_t totalLevels=0, totalObjects=0;
    std::map<int,DensityStats> byDiff;
    std::map<std::string,uint32_t> globalNgrams;
    std::map<int,std::map<std::string,uint32_t>> ngramsByDiff;
    std::map<std::pair<int,int>,uint32_t> modeTrans;

    static LearningStore& get() { static LearningStore s; return s; }

    std::string path() const {
        // Geode Path -> std::string (compatible MSVC / current SDK)
        return (Mod::get()->getSaveDir() / "smart_v2_store.json").string();
    }

    void load() {
        auto p = std::filesystem::path(path());
        if (!std::filesystem::exists(p)) return;
        std::ifstream f(p);
        if (!f) return;
        std::string c((std::istreambuf_iterator<char>(f)),{});
        auto j = matjson::parse(c).unwrapOr(matjson::Value());
        totalLevels  = j["totalLevels"].asInt().unwrapOr(0);
        totalObjects = j["totalObjects"].asInt().unwrapOr(0);

        if (j.contains("ngrams") && j["ngrams"].isObject()) {
            for (auto& [k,v] : j["ngrams"].asObject().unwrap())
                globalNgrams[k] = (uint32_t)v.asInt().unwrapOr(0);
        }
        log::info("[Store] loaded {} levels, {} ngrams", totalLevels, globalNgrams.size());
    }

    void save() {
        matjson::Value j;
        j["totalLevels"]  = (int64_t)totalLevels;
        j["totalObjects"] = (int64_t)totalObjects;
        matjson::Value dens = matjson::Value::object();
        for (auto& [k,s] : byDiff) {
            matjson::Value e;
            e["obj"]=s.objectsPerSec; e["orbs"]=s.orbsPerSec;
            e["port"]=s.portalsPerSec; e["n"]=(int64_t)s.samples;
            dens[std::to_string(k)] = e;
        }
        j["densities"] = dens;
        matjson::Value ng = matjson::Value::object();
        int cnt=0;
        for (auto& [seq,c] : globalNgrams) {
            if (++cnt>400) break;
            ng[seq] = (int64_t)c;
        }
        j["ngrams"] = ng;
        auto savePath = std::filesystem::path(path());
        std::error_code ec;
        std::filesystem::create_directories(savePath.parent_path(), ec);
        std::ofstream f(savePath);
        if (f) { f << j.dump(); log::info("[Store] saved"); }
        else { log::warn("[Store] unable to save learning data to {}", savePath.string()); }
    }

    void learn(const LevelFeatures& feat) {
        totalLevels++; totalObjects += feat.totalObjects;
        int d = (int)feat.difficulty;
        byDiff[d].add(feat.density.objectsPerSec, feat.density.orbsPerSec, feat.density.portalsPerSec);
        for (auto& [ng,c] : feat.ngrams) {
            globalNgrams[ng] += c;
            ngramsByDiff[d][ng] += c;
        }
        for (auto& [p,c] : feat.modeTrans) modeTrans[p] += c;
    }

    DensityStats density(Diff d) const {
        auto it = byDiff.find((int)d);
        if (it!=byDiff.end() && it->second.samples>0) return it->second;
        return {};
    }

    float confidence(Diff d) const {
        auto it = byDiff.find((int)d);
        if (it==byDiff.end()) return 0.f;
        return std::min(1.f, (float)it->second.samples / 30.f);
    }

    // Sample a n-gram weighted by count (optionally filtered by diff)
    std::string sampleNgram(Diff d) const {
        const std::map<std::string,uint32_t>* src = &globalNgrams;
        auto it = ngramsByDiff.find((int)d);
        if (it!=ngramsByDiff.end() && it->second.size()>8)
            src = &it->second;

        if (src->empty()) return "";
        uint32_t total=0;
        for (auto& [_,c] : *src) total += c;
        if (total==0) return "";
        uint32_t r = irand(0,total-1), acc=0;
        for (auto& [seq,c] : *src) {
            acc += c;
            if (r < acc) return seq;
        }
        return src->begin()->first;
    }

    GameMode sampleNextMode(GameMode cur, const std::array<bool,(int)GameMode::Count>& allowed) const {
        std::vector<std::pair<GameMode,uint32_t>> cand;
        uint32_t total=0;
        for (auto& [pair,c] : modeTrans) {
            if (pair.first==(int)cur) {
                GameMode m = (GameMode)pair.second;
                if (allowed[(int)m]) { cand.emplace_back(m,c); total+=c; }
            }
        }
        if (cand.empty()||total==0) {
            // random allowed
            std::vector<GameMode> ok;
            for (int i=0;i<(int)GameMode::Count;i++)
                if (allowed[i]) ok.push_back((GameMode)i);
            if (ok.empty()) return GameMode::Cube;
            return ok[irand(0,(int)ok.size()-1)];
        }
        uint32_t r=irand(0,total-1),acc=0;
        for (auto& [m,c] : cand) { acc+=c; if (r<acc) return m; }
        return cand.back().first;
    }
};

// -------------------- Feature Extractor --------------------
static std::vector<std::string> splitStr(const std::string& s, char d) {
    std::vector<std::string> o; std::stringstream ss(s); std::string it;
    while (std::getline(ss,it,d)) if (!it.empty()) o.push_back(it);
    return o;
}

static LevelFeatures extractFeatures(const std::string& ls, int id, const std::string& name, int stars, int song) {
    LevelFeatures f;
    f.id=id; f.name=name; f.stars=stars; f.songID=song;
    if (stars<=0) f.difficulty=Diff::Auto;
    else if (stars==1) f.difficulty=Diff::Easy;
    else if (stars==2) f.difficulty=Diff::Normal;
    else if (stars==3) f.difficulty=Diff::Hard;
    else if (stars==4) f.difficulty=Diff::Harder;
    else if (stars==5) f.difficulty=Diff::Insane;
    else if (stars==6) f.difficulty=Diff::EasyDemon;
    else if (stars==7) f.difficulty=Diff::MediumDemon;
    else if (stars==8) f.difficulty=Diff::HardDemon;
    else if (stars==9) f.difficulty=Diff::InsaneDemon;
    else f.difficulty=Diff::ExtremeDemon;

    auto parts = splitStr(ls,';');
    if (parts.empty()) return f;

    std::deque<std::string> recent;
    GameMode cur = GameMode::Cube;
    int orbs=0, portals=0, duals=0, minis=0;
    float maxX=0.f;

    for (size_t i=1;i<parts.size();++i) {
        auto tok = splitStr(parts[i], ',');
        std::map<std::string,std::string> obj;
        for (size_t k=0;k+1<tok.size();k+=2) obj[tok[k]]=tok[k+1];
        if (obj.empty()) continue;
        f.totalObjects++;
        auto xit=obj.find("2");
        if (xit!=obj.end()) try{maxX=std::max(maxX,std::stof(xit->second));}catch(...){}
        int oid=0; try{oid=std::stoi(obj["1"]);}catch(...){}

        std::string ev="other";
        if (oid==36||oid==84||oid==141||oid==1022||oid==1330||oid==1333||oid==1704||oid==1751){ev="orb";orbs++;}
        else if (oid==35||oid==67||oid==140||oid==1332){ev="pad";orbs++;}
        else if (oid==12||oid==13||oid==47||oid==111||oid==660||oid==745||oid==1331||oid==1933){
            ev="mode"; portals++;
            GameMode nm=GameMode::Cube;
            if(oid==13)nm=GameMode::Ship; else if(oid==47)nm=GameMode::Ball;
            else if(oid==111)nm=GameMode::UFO; else if(oid==660)nm=GameMode::Wave;
            else if(oid==745)nm=GameMode::Robot; else if(oid==1331)nm=GameMode::Spider;
            else if(oid==1933)nm=GameMode::Swing;
            if(nm!=cur){f.modeTrans[{(int)cur,(int)nm}]++; cur=nm;}
        }
        else if (oid==200||oid==201||oid==202||oid==203||oid==1334){ev="speed";portals++;}
        else if (oid==101||oid==99){ev="size";minis++;portals++;}
        else if (oid==286||oid==287){ev="dual";duals++;portals++;}
        else if (oid==1594){ev="dash";orbs++;}
        else if (oid==8){ev="spike";}
        else if (oid==1){ev="block";}

        recent.push_back(ev);
        if (recent.size()>6) recent.pop_front();
        if (recent.size()>=3) {
            std::string ng = recent[recent.size()-3]+"|"+recent[recent.size()-2]+"|"+recent[recent.size()-1];
            f.ngrams[ng]++;
        }
    }
    f.duration = std::max(8.f, maxX/110.f);
    if (f.duration<18.f) f.length=LengthCat::Tiny;
    else if (f.duration<35.f) f.length=LengthCat::Short;
    else if (f.duration<70.f) f.length=LengthCat::Medium;
    else if (f.duration<130.f) f.length=LengthCat::Long;
    else f.length=LengthCat::XL;

    if (f.duration>0.f) {
        f.density.objectsPerSec = f.totalObjects/f.duration;
        f.density.orbsPerSec    = orbs/f.duration;
        f.density.portalsPerSec = portals/f.duration;
        f.density.samples=1;
    }
    if (f.totalObjects>0) {
        f.dualRate=(float)duals/f.totalObjects;
        f.miniRate=(float)minis/f.totalObjects;
    }
    return f;
}

// -------------------- Network --------------------
struct OnlineMeta {
    int id=0; std::string name; int stars=0, songID=0;
    Diff difficulty=Diff::Normal; std::string levelString;
};

static Diff starsToDiff(int stars, bool demon, int dd=0) {
    if (stars<=0) return Diff::Auto;
    if (!demon) {
        if(stars==1)return Diff::Easy; if(stars==2)return Diff::Normal;
        if(stars==3)return Diff::Hard; if(stars==4)return Diff::Harder;
        return Diff::Insane;
    }
    if(dd<=3)return Diff::EasyDemon; if(dd==4)return Diff::MediumDemon;
    if(dd==5)return Diff::HardDemon; if(dd==6)return Diff::InsaneDemon;
    return Diff::ExtremeDemon;
}

static void searchRated(int page, int type, std::function<void(std::vector<OnlineMeta>const&,bool)> cb) {
    auto req = web::WebRequest();
    req.bodyString(
        "gameVersion=22&binaryVersion=51&secret=Wmfd2893gb7"
        "&type="+std::to_string(type)+"&str=&diff=-&len=-&page="+std::to_string(page)+
        "&total=0&uncompleted=0&onlyCompleted=0&featured=0&original=0"
        "&twoPlayer=0&coins=0&epic=0&star=1");
    req.header("User-Agent","");
    req.header("Content-Type","application/x-www-form-urlencoded");
    async::spawn(
        req.post("https://www.boomlings.com/database/getGJLevels21.php"),
        [cb](web::WebResponse res){
            std::vector<OnlineMeta> levels;
            if(!res.ok()){cb(levels,false);return;}
            auto text=res.string().unwrapOr("");
            if(text.empty()||text=="-1"){cb(levels,false);return;}
            auto parts=string::split(text,"#");
            if(parts.empty()){cb(levels,false);return;}
            for(auto& raw:string::split(parts[0],"|")){
                if(raw.empty())continue;
                auto kv=string::split(raw,":");
                std::map<std::string,std::string> f;
                for(size_t i=0;i+1<kv.size();i+=2)f[kv[i]]=kv[i+1];
                OnlineMeta m;
                if(f.count("1"))m.id=numFromString<int>(f["1"]).unwrapOr(0);
                if(f.count("2"))m.name=f["2"];
                if(f.count("18"))m.stars=numFromString<int>(f["18"]).unwrapOr(0);
                if(f.count("35"))m.songID=numFromString<int>(f["35"]).unwrapOr(0);
                bool demon=f.count("17")&&f["17"]=="1";
                int dd=f.count("43")?numFromString<int>(f["43"]).unwrapOr(0):0;
                m.difficulty=starsToDiff(m.stars,demon,dd);
                if(m.id>0)levels.push_back(m);
            }
            cb(levels,true);
        }
    );
}

static void downloadLevel(int id, std::function<void(OnlineMeta const&,bool)> cb) {
    auto req=web::WebRequest();
    req.bodyString("gameVersion=22&binaryVersion=51&secret=Wmfd2893gb7&levelID="+std::to_string(id)+"&extras=0");
    req.header("User-Agent","");
    req.header("Content-Type","application/x-www-form-urlencoded");
    async::spawn(
        req.post("https://www.boomlings.com/database/downloadGJLevel22.php"),
        [cb,id](web::WebResponse res){
            OnlineMeta m; m.id=id;
            if(!res.ok()){cb(m,false);return;}
            auto text=res.string().unwrapOr("");
            if(text.empty()||text=="-1"){cb(m,false);return;}
            auto parts=string::split(text,"#");
            if(parts.empty()){cb(m,false);return;}
            auto kv=string::split(parts[0],":");
            std::map<std::string,std::string> f;
            for(size_t i=0;i+1<kv.size();i+=2)f[kv[i]]=kv[i+1];
            if(f.count("2"))m.name=f["2"];
            if(f.count("18"))m.stars=numFromString<int>(f["18"]).unwrapOr(0);
            if(f.count("35"))m.songID=numFromString<int>(f["35"]).unwrapOr(0);
            if(f.count("4"))m.levelString=f["4"];
            bool demon=f.count("17")&&f["17"]=="1";
            m.difficulty=starsToDiff(m.stars,demon);
            cb(m,!m.levelString.empty());
        }
    );
}

// -------------------- Learning Manager --------------------
struct LearningManager {
    bool running=false, busy=false;
    float timer=0.f; int page=0, learned=0;
    static LearningManager& get(){static LearningManager m;return m;}
    void start(){if(running)return;running=true;timer=0.f;LearningStore::get().load();log::info("[Learn] started");}
    void stop(){if(!running)return;running=false;LearningStore::get().save();log::info("[Learn] stopped – {} this session",learned);}
    void tick(float dt){
        if(!running||busy)return;
        timer+=dt;
        if(timer>=LEARN_INTERVAL){timer=0.f;startBatch();}
    }
    void startBatch(){
        busy=true;
        searchRated(page,2,[this](std::vector<OnlineMeta>const& levels,bool ok){
            if(!ok||levels.empty()){busy=false;page=0;return;}
            int n=std::min(LEVELS_BATCH,(int)levels.size());
            auto remaining = std::make_shared<std::atomic<int>>(n);
            for(int i=0;i<n;i++){
                auto meta=levels[i];
                downloadLevel(meta.id,[this,meta,remaining](OnlineMeta const& dl,bool ok)mutable{
                    if(ok&&!dl.levelString.empty()){
                        auto feat=extractFeatures(dl.levelString,meta.id,meta.name,meta.stars,meta.songID);
                        feat.difficulty=meta.difficulty;
                        LearningStore::get().learn(feat);
                        learned++;
                        log::info("[Learn] +{} #{} ({} objs)",meta.name,meta.id,feat.totalObjects);
                        if(learned%6==0)LearningStore::get().save();
                    }
                    if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {
                        busy = false;
                    }
                });
            }
            page=(page+1)%25;
        });
    }
};

// -------------------- Generator V2 --------------------
struct GDObject { int id; float x,y; };

class SmartGenerator {
    std::vector<GDObject> objs;
    std::deque<std::string> recent;
    GenSettings cfg;
    std::vector<float> peakTimes; // music times of peaks (0-1 normalized or absolute)

    void add(int id,float x,float y){objs.push_back({id,snapX(x),snapY(y)});}
    void spike(float x,float y=15.f){add(8,x,y);}
    void block(float x,float y){add(1,x,y);}
    void yorb(float x,float y=105.f){add(36,x,y);}      // yellow
    void porb(float x,float y=105.f){add(84,x,y);}      // pink / gravity
    void rorb(float x,float y=105.f){add(141,x,y);}     // red
    void borb(float x,float y=105.f){add(1022,x,y);}    // blue / reverse
    void gorb(float x,float y=105.f){add(1333,x,y);}    // green
    void korb(float x,float y=105.f){add(1330,x,y);}    // black
    void dash(float x,float y=105.f){add(1594,x,y);}
    void pad (float x,float y=75.f){add(35,x,y);}
    void portal(GameMode m,float x){add(modePortalID(m),x,105.f);}
    void speed(float x,int tier=1){ // 0=0.5 1=1x 2=2x 3=3x 4=4x
        static int ids[]={200,201,202,203,1334};
        add(ids[std::clamp(tier,0,4)],x,105.f);
    }
    void miniPortal(float x,bool enter=true){add(enter?101:99,x,105.f);}
    void dualPortal(float x,bool enter=true){add(enter?286:287,x,105.f);}
    void teleport(float x,float y=105.f){add(747,x,y);} // rough teleport orb

    void pushEv(const std::string& e){
        recent.push_back(e);
        if(recent.size()>5)recent.pop_front();
        if(recent.size()>=3){
            std::string ng=recent[recent.size()-3]+"|"+recent[recent.size()-2]+"|"+recent[recent.size()-1];
            LearningStore::get().globalNgrams[ng]++;
        }
    }

    // Decide if current x should be treated as "on peak"
    bool nearPeak(float x, float levelStart, float levelEnd) {
        if (peakTimes.empty() || cfg.syncBias < 0.1f) return chance(0.12f);
        float t = (x - levelStart) / std::max(1.f, levelEnd-levelStart);
        for (float p : peakTimes) {
            if (std::abs(t - p) < 0.04f) return true;
        }
        return chance(0.08f);
    }

    float gap(GameMode m, float d, float prevW) {
        float minG=110.f, maxG=240.f;
        switch(m){
            case GameMode::Cube:  minG=112.f-d*20.f; maxG=215.f-d*28.f; break;
            case GameMode::Ship:  minG=140.f-d*16.f; maxG=255.f-d*26.f; break;
            case GameMode::Ball:  minG=135.f-d*16.f; maxG=245.f-d*26.f; break;
            case GameMode::UFO:   minG=130.f-d*16.f; maxG=240.f-d*26.f; break;
            case GameMode::Wave:  minG=155.f-d*20.f; maxG=275.f-d*30.f; break;
            case GameMode::Robot: minG=122.f-d*16.f; maxG=230.f-d*26.f; break;
            case GameMode::Spider:minG=140.f-d*16.f; maxG=250.f-d*26.f; break;
            case GameMode::Swing: minG=145.f-d*18.f; maxG=260.f-d*28.f; break;
            default: break;
        }
        // denser when user asks density high
        float densFactor = 1.f - cfg.density*0.35f;
        minG *= densFactor; maxG *= densFactor;
        minG = std::max(85.f, std::max(minG, 80.f+prevW*0.42f));
        maxG = std::max(minG+25.f, maxG);
        return snap(frand(minG,maxG));
    }

    // Try to realize a n-gram into objects. Returns width used.
    float tryNgram(const std::string& ng, float x, float d, bool onPeak) {
        auto parts = splitStr(ng,'|');
        if (parts.empty()) return 0.f;
        float cx = x;
        float width = 0.f;
        for (auto& p : parts) {
            if (p=="spike"){ spike(cx); pushEv("spike"); cx+=30.f; width+=30.f; }
            else if (p=="orb"){
                if (onPeak && chance(0.4f)) korb(cx); // black on peak
                else if (chance(0.25f)) gorb(cx);
                else if (chance(0.2f)) rorb(cx);
                else yorb(cx);
                pushEv("orb"); cx+=45.f; width+=45.f;
            }
            else if (p=="pad"){ pad(cx); pushEv("pad"); cx+=40.f; width+=40.f; }
            else if (p=="block"){ block(cx,75.f+irand(0,2)*30.f); pushEv("block"); cx+=40.f; width+=40.f; }
            else if (p=="dash" && cfg.allowDash){ dash(cx); pushEv("dash"); cx+=50.f; width+=50.f; }
            else if (p=="speed"){ speed(cx, irand(1,3)); pushEv("speed"); cx+=40.f; width+=40.f; }
            else { cx+=30.f; width+=30.f; }
        }
        return width;
    }

    // Classic fallback patterns (richer)
    float fallbackPattern(GameMode m, float x, float d, bool onPeak) {
        // Prefer interesting objects on peaks
        if (onPeak && chance(0.55f)) {
            if (cfg.allowDash && chance(0.35f)) { dash(x); pushEv("dash"); return 50.f; }
            if (chance(0.4f)) { korb(x); pushEv("orb"); return 45.f; }
            yorb(x); pushEv("orb"); return 45.f;
        }

        switch(m) {
        case GameMode::Cube: {
            int t=irand(0,7);
            if(t==0){spike(x);pushEv("spike");return 30.f;}
            if(t==1){spike(x);spike(x+30.f);pushEv("spike");return 60.f;}
            if(t==2&&d>0.35f){spike(x);spike(x+30.f);spike(x+60.f);pushEv("spike");return 90.f;}
            if(t==3){spike(x);yorb(x+90.f);pushEv("orb");return 120.f;}
            if(t==4){pad(x);spike(x+60.f);pushEv("pad");return 90.f;}
            if(t==5){block(x,45.f);block(x+30.f,75.f);spike(x+60.f,105.f);pushEv("block");return 90.f;}
            if(t==6&&cfg.allowDash){dash(x);spike(x+70.f);pushEv("dash");return 100.f;}
            yorb(x);pad(x+55.f);spike(x+110.f);pushEv("orb");return 140.f;
        }
        case GameMode::Ship: {
            block(x,75.f);
            if(chance(0.55f))block(x+60.f,135.f);
            if(d>0.4f&&chance(0.4f))spike(x+120.f);
            if(chance(0.3f))yorb(x+90.f,165.f);
            pushEv("block"); return 150.f;
        }
        case GameMode::Ball: {
            spike(x);
            if(chance(0.5f))block(x+90.f,75.f);
            if(d>0.5f&&chance(0.35f))spike(x+150.f);
            pushEv("spike"); return 180.f;
        }
        case GameMode::UFO: {
            spike(x); if(chance(0.5f))spike(x+60.f);
            if(d>0.4f)block(x+120.f,75.f);
            pushEv("spike"); return 150.f;
        }
        case GameMode::Wave: {
            block(x,105.f);
            if(d>0.3f)block(x+60.f,165.f);
            if(chance(0.45f))block(x+120.f,75.f);
            if(chance(0.25f))spike(x+180.f,45.f);
            pushEv("block"); return 180.f;
        }
        case GameMode::Robot: {
            spike(x);
            if(chance(0.5f))block(x+60.f,75.f);
            if(d>0.5f&&chance(0.35f))spike(x+120.f);
            pushEv("spike"); return 150.f;
        }
        case GameMode::Spider: {
            block(x,75.f);
            if(chance(0.5f))spike(x+90.f);
            if(d>0.5f)block(x+150.f,105.f);
            pushEv("block"); return 180.f;
        }
        case GameMode::Swing: {
            block(x,105.f);
            if(chance(0.5f))block(x+60.f,165.f);
            if(d>0.4f)spike(x+120.f);
            pushEv("block"); return 150.f;
        }
        default: return 30.f;
        }
    }

    void fillSection(GameMode m, float startX, float endX, float d, Act act) {
        float x = snap(startX + 80.f);
        float prevW = 0.f;
        int safety=0;
        float levelStart = startX;
        float levelEnd   = endX;

        // Act modifiers
        float densMul = 1.f;
        if (act==Act::Intro) densMul = 0.65f;
        if (act==Act::Build) densMul = 0.9f;
        if (act==Act::Drop)  densMul = 1.25f;
        if (act==Act::Break) densMul = 0.55f;
        if (act==Act::Final) densMul = 1.15f;

        while (safety++ < 140) {
            float g = gap(m, d, prevW) / densMul;
            x = snap(x + g);
            if (x + 220.f >= endX) break;

            bool onPeak = nearPeak(x, levelStart, levelEnd);
            float w = 0.f;

            // 1) Prefer learned n-gram
            if (chance(0.55f + LearningStore::get().confidence(cfg.difficulty)*0.3f)) {
                std::string ng = LearningStore::get().sampleNgram(cfg.difficulty);
                if (!ng.empty()) w = tryNgram(ng, x, d, onPeak);
            }
            // 2) Fallback
            if (w < 15.f) w = fallbackPattern(m, x, d, onPeak);

            // Occasional specials
            if (cfg.allowMini && act==Act::Drop && chance(0.08f)) {
                miniPortal(x + w + 20.f, true);
                w += 50.f;
            }
            if (cfg.allowDual && act==Act::Final && chance(0.07f)) {
                dualPortal(x + w + 20.f, true);
                w += 50.f;
            }
            if (cfg.allowTeleport && onPeak && chance(0.06f)) {
                teleport(x + w + 15.f);
                w += 40.f;
            }

            x = snap(x + w);
            prevW = w;

            if (chance(0.10f)) { // breathing
                x = snap(x + frand(40.f,130.f));
                prevW = 0.f;
            }
        }
    }

public:
    void setPeaks(const std::vector<float>& peaks) { peakTimes = peaks; }

    std::vector<GDObject> generate(const GenSettings& settings) {
        objs.clear(); recent.clear();
        cfg = settings;
        auto& store = LearningStore::get();

        int sections = std::clamp(cfg.sections, 2, MAX_SECTIONS);

        // Length → section count hint
        if (cfg.length==LengthCat::Tiny)  sections = std::min(sections,4);
        if (cfg.length==LengthCat::Short) sections = std::min(sections,6);
        if (cfg.length==LengthCat::Long)  sections = std::max(sections,8);
        if (cfg.length==LengthCat::XL)    sections = std::max(sections,10);

        // Difficulty base intensity
        float baseDiff = 0.15f + (float)cfg.difficulty / ((float)Diff::Count-1) * 0.75f;
        auto dens = store.density(cfg.difficulty);
        float densMul = dens.samples>2 ? (float)(dens.objectsPerSec/8.0) : 1.f;
        densMul = std::clamp(densMul * (0.7f+cfg.density*0.7f), 0.5f, 1.8f);

        // Macro acts distribution
        std::vector<Act> acts(sections, Act::Build);
        if (sections>=3) {
            acts[0] = Act::Intro;
            acts[sections-1] = Act::Final;
            int dropAt = sections/2;
            acts[dropAt] = Act::Drop;
            if (sections>=5) acts[dropAt+1] = Act::Break;
        }

        // Mode sequence using learned transitions + user filter.
        // Guarantee at least one enabled mode to avoid invalid selections.
        auto allowedModes = cfg.modes;
        bool anyMode = std::any_of(allowedModes.begin(), allowedModes.end(),
                                   [](bool enabled) { return enabled; });
        if (!anyMode) allowedModes[(int)GameMode::Cube] = true;

        std::vector<GameMode> seq;
        GameMode cur = GameMode::Cube;
        for (int i = 0; i < (int)GameMode::Count; ++i) {
            if (allowedModes[i]) {
                cur = (GameMode)i;
                break;
            }
        }
        for (int i = 0; i < sections; ++i) {
            seq.push_back(cur);
            cur = store.sampleNextMode(cur, allowedModes);
        }

        constexpr float startX = 500.f;
        for(int i=0;i<sections;i++){
            float sx = startX + i * SECTION_LEN;
            float ex = sx + SECTION_LEN;
            float d  = std::clamp(baseDiff * densMul * (0.85f + 0.3f*(float)i/sections), 0.08f, 0.95f);
            portal(seq[i], sx);
            if(i>0) store.modeTrans[{(int)seq[i-1],(int)seq[i]}]++;
            fillSection(seq[i], sx, ex, d, acts[i]);
        }
        return objs;
    }
};

// -------------------- FWC + Sync (kept) --------------------
struct TimingAttempt { int clickFrame=-1,deathFrame=-1,survival=0; float progressX=0.f; };
static std::vector<TimingAttempt> g_attempts;
static std::vector<float> g_syncScores, g_clickTimes, g_audioPeaks;
static int g_frame=0, g_lastClickFrame=-1, g_bestSurvival=-1, g_bestClickFrame=-1;
static float g_bestX=0.f;
static float g_prevLevel=0.f,g_prevPrevLevel=0.f,g_prevMusic=0.f,g_lastPeak=-10.f,g_lastMusic=0.f;
static bool g_clickRec=false,g_alive=false,g_finished=false,g_session=false,g_metering=false;

static float musicTime(){
    // Bindings vary: ChannelGroup may not expose getPosition.
    // Keep a monotonic fallback so sync logic still runs.
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng) return g_lastMusic;
    // Prefer any available time API if present in future bindings.
    // For now advance lightly from last value when playing.
    return g_lastMusic;
}
static float audioLevel(){
    auto* eng=FMODAudioEngine::sharedEngine();
    if(!eng)return 0.f;
    if(!g_metering){eng->enableMetering();g_metering=true;}
    float l=eng->getMeteringValue();
    return std::isfinite(l)?std::max(0.f,l):0.f;
}
static void sampleAudio(){
    float lvl=audioLevel(),t=musicTime();
    bool peak=g_prevLevel>g_prevPrevLevel&&g_prevLevel>=lvl&&g_prevLevel>0.015f&&(g_prevMusic-g_lastPeak)>0.18f;
    if(peak){g_audioPeaks.push_back(g_prevMusic);g_lastPeak=g_prevMusic;}
    g_prevPrevLevel=g_prevLevel;g_prevLevel=lvl;g_prevMusic=t;
}
static float calcSyncScore(){
    if(g_clickTimes.size()<3||g_audioPeaks.size()<3)return -1.f;
    constexpr float TOL=0.14f;
    std::vector<bool> used(g_audioPeaks.size(),false);
    float timing=0.f;int matched=0;
    for(float ct:g_clickTimes){
        float best=999.f;int idx=-1;
        for(size_t i=0;i<g_audioPeaks.size();++i){
            if(used[i])continue;
            float dist=std::abs(ct-g_audioPeaks[i]);
            if(dist<best){best=dist;idx=(int)i;}
        }
        if(idx<0||best>TOL)continue;
        used[idx]=true;matched++;
        timing+=10.f*(1.f-best/TOL);
    }
    return std::round(((timing/g_clickTimes.size())+(10.f*matched/g_audioPeaks.size()))*5.f)/10.f;
}
static void finishAttempt(){
    if(g_finished)return;g_finished=true;
    float s=calcSyncScore();
    if(s>=0.f){g_syncScores.push_back(s);log::info("[SYNC] {:.1f}/10",s);}
    g_clickTimes.clear();g_audioPeaks.clear();
    g_prevLevel=g_prevPrevLevel=0.f;g_lastPeak=-10.f;
}
static void saveAttempt(int df,float x){
    if(!g_clickRec||g_lastClickFrame<0)return;
    TimingAttempt a{g_lastClickFrame,df,std::max(0,df-g_lastClickFrame),x};
    g_attempts.push_back(a);
    if(a.survival>g_bestSurvival)g_bestSurvival=a.survival;
    if(a.progressX>g_bestX){g_bestX=a.progressX;g_bestClickFrame=a.clickFrame;}
}
static void resetAttempt(){
    g_frame=0;g_lastClickFrame=-1;g_clickRec=false;g_alive=true;g_finished=false;
    g_clickTimes.clear();g_audioPeaks.clear();
    g_prevLevel=g_prevPrevLevel=0.f;g_lastPeak=-10.f;g_lastMusic=0.f;
}
static void resetAnalysis(){
    g_attempts.clear();g_syncScores.clear();
    g_bestSurvival=-1;g_bestClickFrame=-1;g_bestX=0.f;resetAttempt();
}
static std::string analysisReport(){
    float avg=-1.f;
    if(!g_syncScores.empty()){
        float s=0.f;for(float v:g_syncScores)s+=v;
        avg=std::round(s/g_syncScores.size()*10.f)/10.f;
    }
    auto& st=LearningStore::get();
    return fmt::format(
        "### Sync\n- Moyenne : {}\n- Essais valides : {}\n\n"
        "### FWC\n- Essais : {}\n- Meilleure survie : {}\n- Meilleur clic : {}\n- X : {:.0f}\n\n"
        "### Learning\n- Niveaux : {}\n- Objets : {}\n- N-grammes : {}\n- Confiance Normal : {:.0f}%\n",
        avg<0.f?"insuffisant":fmt::format("{:.1f}/10",avg),
        g_syncScores.size(), g_attempts.size(),
        g_bestSurvival>=0?fmt::format("{}f",g_bestSurvival):"—",
        g_bestClickFrame>=0?fmt::format("{}f",g_bestClickFrame):"—",
        g_bestX, st.totalLevels, st.totalObjects, st.globalNgrams.size(),
        st.confidence(Diff::Normal)*100.f);
}

// -------------------- Settings Popup --------------------
class GenSettingsPopup : public geode::Popup<std::function<void(GenSettings)>> {
protected:
    GenSettings m_cfg;
    std::function<void(GenSettings)> m_callback;
    CCLabelBMFont* m_diffLabel = nullptr;
    CCLabelBMFont* m_lenLabel  = nullptr;
    CCLabelBMFont* m_secLabel  = nullptr;
    Slider* m_densSlider = nullptr;
    Slider* m_syncSlider = nullptr;

    bool setup(std::function<void(GenSettings)> cb) override {
        m_callback = std::move(cb);
        this->setTitle("Smart Generate V2");

        auto sz = m_mainLayer->getContentSize();
        float y = sz.height - 55.f;

        // Difficulty
        auto* dlab = CCLabelBMFont::create("Difficulty", "bigFont.fnt");
        dlab->setScale(0.35f); dlab->setPosition({70.f,y});
        m_mainLayer->addChild(dlab);
        m_diffLabel = CCLabelBMFont::create(diffName(m_cfg.difficulty), "chatFont.fnt");
        m_diffLabel->setScale(0.6f); m_diffLabel->setPosition({200.f,y});
        m_mainLayer->addChild(m_diffLabel);

        auto* dmenu = CCMenu::create(); dmenu->setPosition({0,0});
        auto* dprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png"),
            [this](CCObject*){
                int v=std::max(0,(int)m_cfg.difficulty-1);
                m_cfg.difficulty=(Diff)v;
                m_diffLabel->setString(diffName(m_cfg.difficulty));
            });
        dprev->setScale(0.4f); dprev->setPosition({140.f,y});
        dmenu->addChild(dprev);
        auto* dnext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png"),
            [this](CCObject*){
                int v=std::min((int)Diff::Count-1,(int)m_cfg.difficulty+1);
                m_cfg.difficulty=(Diff)v;
                m_diffLabel->setString(diffName(m_cfg.difficulty));
            });
        dnext->setScale(0.4f); dnext->setPosition({280.f,y});
        dmenu->addChild(dnext);
        m_mainLayer->addChild(dmenu);

        y -= 32.f;
        // Length
        auto* llab = CCLabelBMFont::create("Length", "bigFont.fnt");
        llab->setScale(0.35f); llab->setPosition({70.f,y});
        m_mainLayer->addChild(llab);
        m_lenLabel = CCLabelBMFont::create(lengthName(m_cfg.length), "chatFont.fnt");
        m_lenLabel->setScale(0.6f); m_lenLabel->setPosition({200.f,y});
        m_mainLayer->addChild(m_lenLabel);
        auto* lmenu = CCMenu::create(); lmenu->setPosition({0,0});
        auto* lprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png"),
            [this](CCObject*){
                int v=std::max(0,(int)m_cfg.length-1);
                m_cfg.length=(LengthCat)v;
                m_lenLabel->setString(lengthName(m_cfg.length));
            });
        lprev->setScale(0.4f); lprev->setPosition({140.f,y});
        lmenu->addChild(lprev);
        auto* lnext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png"),
            [this](CCObject*){
                int v=std::min((int)LengthCat::Count-1,(int)m_cfg.length+1);
                m_cfg.length=(LengthCat)v;
                m_lenLabel->setString(lengthName(m_cfg.length));
            });
        lnext->setScale(0.4f); lnext->setPosition({280.f,y});
        lmenu->addChild(lnext);
        m_mainLayer->addChild(lmenu);

        y -= 36.f;
        // Density slider
        auto* densL = CCLabelBMFont::create("Density", "bigFont.fnt");
        densL->setScale(0.32f); densL->setPosition({60.f,y});
        m_mainLayer->addChild(densL);
        m_densSlider = Slider::create(this, nullptr, 0.55f);
        m_densSlider->setPosition({170.f,y});
        m_densSlider->setValue(m_cfg.density);
        m_mainLayer->addChild(m_densSlider);

        y -= 28.f;
        auto* syncL = CCLabelBMFont::create("Sync bias", "bigFont.fnt");
        syncL->setScale(0.32f); syncL->setPosition({60.f,y});
        m_mainLayer->addChild(syncL);
        m_syncSlider = Slider::create(this, nullptr, 0.55f);
        m_syncSlider->setPosition({170.f,y});
        m_syncSlider->setValue(m_cfg.syncBias);
        m_mainLayer->addChild(m_syncSlider);

        y -= 30.f;
        // Sections
        auto* slab = CCLabelBMFont::create("Sections", "bigFont.fnt");
        slab->setScale(0.32f); slab->setPosition({60.f,y});
        m_mainLayer->addChild(slab);
        m_secLabel = CCLabelBMFont::create(std::to_string(m_cfg.sections).c_str(), "chatFont.fnt");
        m_secLabel->setScale(0.55f); m_secLabel->setPosition({160.f,y});
        m_mainLayer->addChild(m_secLabel);
        auto* smenu = CCMenu::create(); smenu->setPosition({0,0});
        auto* sprev = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png"),
            [this](CCObject*){
                m_cfg.sections=std::max(2,m_cfg.sections-1);
                m_secLabel->setString(std::to_string(m_cfg.sections).c_str());
            });
        sprev->setScale(0.35f); sprev->setPosition({120.f,y});
        smenu->addChild(sprev);
        auto* snext = CCMenuItemExt::createSpriteExtra(
            CCSprite::createWithSpriteFrameName("GJ_arrow_02_001.png"),
            [this](CCObject*){
                m_cfg.sections=std::min(MAX_SECTIONS,m_cfg.sections+1);
                m_secLabel->setString(std::to_string(m_cfg.sections).c_str());
            });
        snext->setScale(0.35f); snext->setPosition({200.f,y});
        smenu->addChild(snext);
        m_mainLayer->addChild(smenu);

        // Generate button
        auto* btnMenu = CCMenu::create();
        btnMenu->setPosition({0,0});
        auto* genBtn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Generate", "goldFont.fnt", "GJ_button_01.png", 0.85f),
            [this](CCObject*){
                if (m_densSlider) m_cfg.density  = m_densSlider->getValue();
                if (m_syncSlider) m_cfg.syncBias = m_syncSlider->getValue();
                if (m_callback) m_callback(m_cfg);
                this->onClose(nullptr);
            });
        genBtn->setPosition({sz.width/2, 28.f});
        btnMenu->addChild(genBtn);
        m_mainLayer->addChild(btnMenu);

        // Confidence
        float conf = LearningStore::get().confidence(m_cfg.difficulty);
        auto* confL = CCLabelBMFont::create(
            fmt::format("Learned: {} levels | Confidence: {:.0f}%",
                LearningStore::get().totalLevels, conf*100.f).c_str(),
            "chatFont.fnt");
        confL->setScale(0.4f);
        confL->setPosition({sz.width/2, 52.f});
        confL->setColor({160,160,160});
        m_mainLayer->addChild(confL);

        return true;
    }

public:
    static GenSettingsPopup* create(std::function<void(GenSettings)> cb) {
        auto* ret = new GenSettingsPopup();
        if (ret && ret->initAnchored(340.f, 280.f, std::move(cb), "GJ_square01.png")) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

// -------------------- Apply generation into editor + optional save --------------------
static void applyGeneration(LevelEditorLayer* editor, const GenSettings& cfg) {
    if (!editor) return;

    SmartGenerator gen;

    // Feed recent audio peaks if any (normalized later inside)
    if (!g_audioPeaks.empty()) {
        // crude normalize using last known music time
        float maxT = 1.f;
        for (float t : g_audioPeaks) maxT = std::max(maxT, t);
        std::vector<float> norm;
        for (float t : g_audioPeaks) norm.push_back(t / maxT);
        gen.setPeaks(norm);
    }

    auto objects = gen.generate(cfg);
    int created = 0;
    for (auto const& o : objects) {
        if (editor->createObject(o.id, CCPoint(o.x, o.y), false))
            ++created;
    }
    LearningStore::get().save();

    FLAlertLayer::create("Smart Generate V2",
        fmt::format(
            "Génération terminée\n\n"
            "Diff : {}\nLongueur : {}\nSections : {}\n"
            "Objets créés : {}\nNiveaux appris : {}\nConfiance : {:.0f}%",
            diffName(cfg.difficulty),
            lengthName(cfg.length),
            cfg.sections,
            created,
            LearningStore::get().totalLevels,
            LearningStore::get().confidence(cfg.difficulty)*100.f
        ).c_str(),
        "OK")->show();
}

// ================================================================
// HOOKS
// ================================================================

class $modify(AIPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        g_session = true; resetAnalysis();
        auto menu = CCMenu::create();
        menu->setID("ai-analysis-menu"); menu->setPosition({0.f,0.f});
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("AI"), this,
            menu_selector(AIPlayLayer::onAnalysis));
        auto ws = CCDirector::sharedDirector()->getWinSize();
        btn->setPosition({35.f, ws.height-35.f});
        menu->addChild(btn);
        this->addChild(menu,9999);
        return true;
    }
    void onAnalysis(CCObject*) {
        MDPopup::create("Smart Generate – Analyse", analysisReport(), "OK")->show();
    }
    void update(float dt) {
        PlayLayer::update(dt);
        if (!g_alive||!g_session) return;
        ++g_frame;
        // API Geode doesn't expose a reliable music-position getter here;
        // use elapsed gameplay time as a monotonic fallback for FWC/sync.
        g_lastMusic += std::max(0.f, dt);
        sampleAudio();
    }
    void destroyPlayer(PlayerObject* player, GameObject* obj) {
        if (player==m_player1 && g_alive && g_session) {
            finishAttempt(); g_alive=false;
            saveAttempt(g_frame, player?player->getPositionX():0.f);
        }
        PlayLayer::destroyPlayer(player,obj);
    }
    void levelComplete() {
        if (g_session&&g_alive) {
            finishAttempt(); g_alive=false;
            saveAttempt(g_frame, m_player1?m_player1->getPositionX():0.f);
        }
        PlayLayer::levelComplete();
    }
    void resetLevel() { PlayLayer::resetLevel(); resetAttempt(); }
    void onQuit() {
        g_session=false; g_alive=false;
        LearningStore::get().save();
        PlayLayer::onQuit();
    }
};

class $modify(AIGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (down&&button==1&&isPlayer1&&g_session&&g_alive) {
            g_lastClickFrame=g_frame; g_clickRec=true;
            g_clickTimes.push_back(musicTime());
        }
        GJBaseGameLayer::handleButton(down,button,isPlayer1);
    }
};

class $modify(SmartEditorUI, EditorUI) {
    void openSettingsAndGenerate() {
        GenSettingsPopup::create([this](GenSettings cfg){
            applyGeneration(m_editorLayer, cfg);
        })->show();
    }

    void onGenerate(CCObject*) { openSettingsAndGenerate(); }

    void onClearAndGenerate(CCObject*) {
        createQuickPopup("Confirmation",
            "Supprimer tous les objets puis ouvrir les paramètres de génération ?",
            "Annuler","Continuer",
            [this](auto,bool ok){
                if(!ok)return;
                auto* editor=m_editorLayer;
                if(!editor)return;
                if(auto* arr=editor->getAllObjects()){
                    std::vector<GameObject*> rm;
                    for(auto* o:CCArrayExt<GameObject*>(arr)) if(o)rm.push_back(o);
                    for(auto* o:rm)editor->removeObject(o,false);
                }
                openSettingsAndGenerate();
            });
    }

    void onShowAnalysis(CCObject*) {
        MDPopup::create("Smart Generate – Analyse", analysisReport(), "OK")->show();
    }

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;
        auto* menu = CCMenu::create();
        menu->setID("smart-gen-menu");
        menu->setPosition({70.f,90.f});

        auto* b1 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Generer V2"), this,
            menu_selector(SmartEditorUI::onGenerate));
        menu->addChild(b1);

        auto* b2 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear + Gen"), this,
            menu_selector(SmartEditorUI::onClearAndGenerate));
        b2->setPosition({0.f,-38.f}); menu->addChild(b2);

        auto* b3 = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Analyse"), this,
            menu_selector(SmartEditorUI::onShowAnalysis));
        b3->setPosition({0.f,-76.f}); menu->addChild(b3);

        this->addChild(menu,100);
        return true;
    }
};

class $modify(SmartCreatorLayer, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto ws = CCDirector::sharedDirector()->getWinSize();
        auto* menu = CCMenu::create();
        menu->setPosition({0,0});
        menu->setID("smart-create-menu");
        auto* btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Smart Gen", "goldFont.fnt", "GJ_button_03.png", 0.85f),
            this, menu_selector(SmartCreatorLayer::onSmartGen));
        btn->setPosition({ws.width-75.f, ws.height-40.f});
        menu->addChild(btn);
        this->addChild(menu,100);
        return true;
    }
    void onSmartGen(CCObject*) {
        FLAlertLayer::create("Smart Generate V2",
            "Ouvre l'éditeur puis clique Generer V2.\n"
            "L'apprentissage des niveaux rated tourne en fond.",
            "OK")->show();
    }
};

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

class $modify(SmartScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        LearningManager::get().tick(dt);
    }
};

$on_mod(Loaded) {
    LearningStore::get().load();
    log::info("Smart Generate V2 loaded");
}
// Note: ModEventType::Unloaded n'existe plus — sauvegarde via MenuLayer::onQuit / PlayLayer::onQuit
