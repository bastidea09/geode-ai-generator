
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

#include <random>
#include <vector>
#include <algorithm>
#include <cmath>
#include <limits>

using namespace geode::prelude;

// ============================================================
// GD AI GENERATOR V3 + FWC LOGGER + RANDOM TIMING SEARCH
// ============================================================

struct GDObject {
    int id;
    float x;
    float y;
};

struct GeneratorConfig {
    int sections = 6;
    float startX = 600.f;
    float sectionLength = 900.f;
};

class CubeGenerator {
private:
    std::mt19937 rng{std::random_device{}()};
    std::vector<GDObject> objects;

    float randomFloat(float a, float b) {
        return std::uniform_real_distribution<float>(a, b)(rng);
    }

    int randomInt(int a, int b) {
        return std::uniform_int_distribution<int>(a, b)(rng);
    }

    bool chance(float p) {
        return randomFloat(0.f, 1.f) < p;
    }

    void addObject(int id, float x, float y) {
        objects.push_back({id, x, y});
    }

    void addSpike(float x) {
        addObject(8, x, 15.f);
    }

    float calculateDifficulty(int section, int total) {
        if (total <= 1) return 0.5f;
        float progress = float(section) / float(total - 1);
        return 0.20f + progress * 0.65f;
    }

    float calculateGap(float difficulty) {
        float minGap = std::max(95.f, 145.f - difficulty * 35.f);
        float maxGap = std::max(minGap + 30.f, 300.f - difficulty * 65.f);

        float gap = randomFloat(minGap, maxGap);

        if (chance(0.17f))
            gap += randomFloat(80.f, 180.f);

        return gap;
    }

    int chooseObstacle(float difficulty) {
        int roll = randomInt(0, 100);

        float tripleChance = difficulty * 12.f;
        float doubleChance = 25.f + difficulty * 18.f;

        if (roll < tripleChance) return 3;
        if (roll < tripleChance + doubleChance) return 2;
        if (roll < tripleChance + doubleChance + 15.f) return 4;

        return 1;
    }

    void generateSection(float startX, float difficulty) {
        float x = startX;
        float endX = startX + 900.f;

        int safety = 0;

        while (x < endX && safety++ < 100) {
            x += calculateGap(difficulty);

            if (x >= endX)
                break;

            int type = chooseObstacle(difficulty);

            if (type == 3 && difficulty < 0.45f)
                type = 2;

            switch (type) {
                case 1:
                    addSpike(x);
                    x += 30.f;
                    break;

                case 2:
                    addSpike(x);
                    addSpike(x + 30.f);
                    x += 60.f;
                    break;

                case 3:
                    addSpike(x);
                    addSpike(x + 30.f);
                    addSpike(x + 60.f);
                    x += 90.f;
                    break;

                case 4:
                    addSpike(x);
                    addSpike(x + 60.f);
                    x += 90.f;
                    break;
            }

            if (chance(0.12f))
                x += randomFloat(100.f, 180.f);
        }
    }

    void generateGround(float endX) {
        for (float x = 0.f; x <= endX; x += 30.f)
            addObject(1, x, 0.f);
    }

public:
    std::vector<GDObject> generate(int numSections) {
        objects.clear();

        numSections = std::clamp(numSections, 2, 15);

        GeneratorConfig config;
        config.sections = numSections;

        float endX = config.startX;

        for (int i = 0; i < numSections; i++) {
            float difficulty = calculateDifficulty(i, numSections);
            float sectionStart = config.startX + i * config.sectionLength;

            generateSection(sectionStart, difficulty);
            endX = sectionStart + config.sectionLength;
        }

        endX += 600.f;
        generateGround(endX);

        return objects;
    }
};

// ============================================================
// FWC + PATHFINDER DATA
// ============================================================

struct TimingAttempt {
    int clickFrame = -1;
    int deathFrame = -1;
    int survivalFrames = 0;
};

static std::vector<TimingAttempt> g_attempts;

static int g_currentFrame = 0;
static int g_lastClickFrame = -1;
static int g_bestSurvival = -1;
static int g_bestClickFrame = -1;

static bool g_clickRecorded = false;
static bool g_attemptAlive = false;

static std::mt19937 g_rng{std::random_device{}()};

// ============================================================
// RANDOM FRAME SEARCH
// ============================================================

static int randomCandidate(int minFrame, int maxFrame) {
    if (maxFrame < minFrame)
        std::swap(minFrame, maxFrame);

    std::uniform_int_distribution<int> dist(minFrame, maxFrame);
    return dist(g_rng);
}

static int getNextCandidate() {
    // Exploration autour du meilleur résultat connu.
    if (g_bestClickFrame >= 0) {
        int minFrame = std::max(0, g_bestClickFrame - 20);
        int maxFrame = g_bestClickFrame + 20;

        return randomCandidate(minFrame, maxFrame);
    }

    // Première exploration.
    return randomCandidate(1, 120);
}

// ============================================================
// PLAYLAYER HOOK
// ============================================================

class $modify(AIPlayLayer, PlayLayer) {

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects))
            return false;

        g_currentFrame = 0;
        g_lastClickFrame = -1;
        g_clickRecorded = false;
        g_attemptAlive = true;

        return true;
    }

    void update(float dt) {
        PlayLayer::update(dt);

        if (!g_attemptAlive)
            return;

        g_currentFrame++;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (player == m_player1 && g_attemptAlive) {
            g_attemptAlive = false;

            if (g_clickRecorded && g_lastClickFrame >= 0) {
                TimingAttempt result;

                result.clickFrame = g_lastClickFrame;
                result.deathFrame = g_currentFrame;
                result.survivalFrames =
                    std::max(0, g_currentFrame - g_lastClickFrame);

                g_attempts.push_back(result);

                if (result.survivalFrames > g_bestSurvival) {
                    g_bestSurvival = result.survivalFrames;
                    g_bestClickFrame = result.clickFrame;
                }

                log::info(
                    "[FWC] Clic frame {} | Mort frame {} | Survie {} frames",
                    result.clickFrame,
                    result.deathFrame,
                    result.survivalFrames
                );

                log::info(
                    "[PATHFINDER] Essais : {} | Meilleur résultat : {} frames",
                    g_attempts.size(),
                    g_bestSurvival
                );
            }
        }

        PlayLayer::destroyPlayer(player, object);
    }

    void resetLevel() {
        g_currentFrame = 0;
        g_lastClickFrame = -1;
        g_clickRecorded = false;
        g_attemptAlive = true;

        PlayLayer::resetLevel();
    }

    void onQuit() {
        g_attemptAlive = false;
        PlayLayer::onQuit();
    }
};

// ============================================================
// INPUT HOOK
// ============================================================

class $modify(AIGameLayer, GJBaseGameLayer) {

    void handleButton(bool down, int button, bool isPlayer1) {
        if (button == 1 && down && isPlayer1) {
            g_lastClickFrame = g_currentFrame;
            g_clickRecorded = true;

            log::info(
                "[FWC] Clic enregistré à la frame {}",
                g_lastClickFrame
            );
        }

        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

// ============================================================
// EDITOR INTERFACE
// ============================================================

class $modify(MyEditorUI, EditorUI) {

    void onGenerate(CCObject*) {
        auto editor = LevelEditorLayer::get();

        if (!editor)
            return;

        int sections = 6;

        if (auto mod = Mod::get())
            sections = mod->getSettingValue<int>("sections");

        CubeGenerator generator;
        auto objects = generator.generate(sections);

        int created = 0;

        for (auto const& obj : objects) {
            auto result = editor->createObject(
                obj.id,
                CCPoint(obj.x, obj.y),
                true
            );

            if (result)
                created++;
        }

        FLAlertLayer::create(
            "GD AI Generator V3",
            fmt::format(
                "Génération terminée !\n\n"
                "Sections : {}\n"
                "Objets demandés : {}\n"
                "Objets créés : {}",
                sections,
                objects.size(),
                created
            ).c_str(),
            "OK"
        )->show();
    }

    void onClearAndGenerate(CCObject*) {
        auto editor = LevelEditorLayer::get();

        if (!editor)
            return;

        auto objs = editor->getAllObjects();

        if (objs) {
            std::vector<GameObject*> toRemove;

            for (auto* obj : CCArrayExt<GameObject*>(objs)) {
                if (obj)
                    toRemove.push_back(obj);
            }

            for (auto* obj : toRemove)
                editor->removeObject(obj, true);
        }

        onGenerate(nullptr);
    }

    void onShowPathfinder(CCObject*) {
        int candidate = getNextCandidate();

        std::string report = fmt::format(
            "Essais enregistrés : {}\n"
            "Meilleure survie : {} frames\n"
            "Frame du meilleur clic : {}\n\n"
            "Prochaine frame candidate : {}\n\n"
            "Attention : cette version propose une frame "
            "à tester, mais ne déclenche pas automatiquement le clic.",
            g_attempts.size(),
            g_bestSurvival,
            g_bestClickFrame,
            candidate
        );

        FLAlertLayer::create(
            "Pathfinder / FWC",
            report.c_str(),
            "OK"
        )->show();

        log::info("[PATHFINDER] Candidate proposée : {}", candidate);
    }

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor))
            return false;

        auto menu = CCMenu::create();
        menu->setID("ai-generator-menu");
        menu->setPosition({60.f, 80.f});

        auto genBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Generer IA"),
            this,
            menu_selector(MyEditorUI::onGenerate)
        );

        menu->addChild(genBtn);

        auto clearBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear + Generer"),
            this,
            menu_selector(MyEditorUI::onClearAndGenerate)
        );

        clearBtn->setPosition({0.f, -40.f});
        menu->addChild(clearBtn);

        auto pathBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Pathfinder / FWC"),
            this,
            menu_selector(MyEditorUI::onShowPathfinder)
        );

        pathBtn->setPosition({0.f, -80.f});
        menu->addChild(pathBtn);

        this->addChild(menu, 100);

        return true;
    }
};
