#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

#include <random>
#include <vector>
#include <algorithm>
#include <cmath>
#include <string>

using namespace geode::prelude;

// ============================================================
// GD AI GENERATOR V9
// ============================================================

static constexpr float GRID = 30.f;
static constexpr int MODE_COUNT = 7;

static constexpr float SECTION_LENGTH = 1800.f;
static constexpr float MAX_GROUP_WIDTH = 210.f;

enum class GameMode {
    Cube,
    Ship,
    Ball,
    UFO,
    Wave,
    Robot,
    Spider
};

struct ModeInfo {
    GameMode mode;
    int portalID;
    const char* name;
};

static const ModeInfo MODES[] = {
    {GameMode::Cube,   12,   "Cube"},
    {GameMode::Ship,   13,   "Ship"},
    {GameMode::Ball,   47,   "Ball"},
    {GameMode::UFO,    111,  "UFO"},
    {GameMode::Wave,   660,  "Wave"},
    {GameMode::Robot,  745,  "Robot"},
    {GameMode::Spider, 1331, "Spider"}
};

static_assert(
    sizeof(MODES) / sizeof(MODES[0]) == MODE_COUNT,
    "MODE_COUNT incorrect"
);

// ============================================================
// OUTILS
// ============================================================

// Les gaps et les largeurs sont des multiples de 30.
// Les objets de GD sont centrés sur 15 + 30k, en X comme en Y.

static float snap(float value) {
    return std::round(value / GRID) * GRID;
}

static float snapX(float value) {
    return std::round(value / GRID) * GRID + GRID / 2.f;
}

static float snapY(float value) {
    return 15.f + std::round((value - 15.f) / GRID) * GRID;
}

// ============================================================
// GENERATEUR
// ============================================================

struct GDObject {
    int id;
    float x;
    float y;
};

class MultiModeGenerator {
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

    void add(int id, float x, float y) {
        objects.push_back({id, snapX(x), snapY(y)});
    }

    void spike(float x, float y = 15.f) {
        add(8, x, y);
    }

    void portal(GameMode mode, float x) {
        for (auto const& info : MODES) {
            if (info.mode == mode) {
                add(info.portalID, x, 105.f);
                return;
            }
        }
    }

    float difficulty(int section, int total) {
        if (total <= 1)
            return 0.25f;

        float p = float(section) / float(total - 1);
        return 0.20f + p * 0.70f;
    }

    // prevWidth : largeur du groupe précédent.
    // Plus le groupe précédent est large, plus il faut
    // d'espace pour atterrir et re-sauter.

    float modeGap(GameMode mode, float d, float prevWidth) {
        float minGap = 110.f;
        float maxGap = 230.f;

        switch (mode) {
            case GameMode::Cube:
                minGap = 120.f - d * 25.f;
                maxGap = 230.f - d * 35.f;
                break;

            case GameMode::Ship:
                minGap = 150.f - d * 20.f;
                maxGap = 270.f - d * 30.f;
                break;

            case GameMode::Ball:
                minGap = 150.f - d * 20.f;
                maxGap = 260.f - d * 30.f;
                break;

            case GameMode::UFO:
                minGap = 140.f - d * 20.f;
                maxGap = 250.f - d * 30.f;
                break;

            case GameMode::Wave:
                minGap = 170.f - d * 25.f;
                maxGap = 290.f - d * 35.f;
                break;

            case GameMode::Robot:
                minGap = 130.f - d * 20.f;
                maxGap = 240.f - d * 30.f;
                break;

            case GameMode::Spider:
                minGap = 150.f - d * 20.f;
                maxGap = 260.f - d * 30.f;
                break;
        }

        minGap = std::max(90.f, minGap);
        minGap = std::max(minGap, 90.f + prevWidth * 0.5f);
        maxGap = std::max(minGap + 30.f, maxGap);

        return snap(randomFloat(minGap, maxGap));
    }

    // Chaque fonction retourne la largeur du groupe.
    // Les blocs flottants laissent au moins deux cases
    // libres en dessous (centre à 75 ou plus).

    float generateCube(float x, float d) {
        int type = randomInt(1, 4);

        if (type == 1) {
            spike(x);
            return 30.f;
        }

        if (type == 2) {
            spike(x);
            spike(x + 30.f);
            return 60.f;
        }

        if (type == 3 && d > 0.4f) {
            spike(x);
            spike(x + 30.f);
            spike(x + 60.f);
            return 90.f;
        }

        spike(x);
        spike(x + 60.f);
        return 90.f;
    }

    float generateShip(float x, float d) {
        add(1, x, 75.f);

        if (chance(0.5f))
            add(1, x + 60.f, 135.f);

        if (d > 0.5f && chance(0.35f))
            spike(x + 120.f);

        return 150.f;
    }

    float generateBall(float x, float d) {
        spike(x);

        if (chance(0.45f))
            add(1, x + 90.f, 75.f);

        if (d > 0.55f && chance(0.3f))
            spike(x + 150.f);

        return 180.f;
    }

    float generateUFO(float x, float d) {
        spike(x);

        if (chance(0.5f))
            spike(x + 60.f);

        if (d > 0.5f)
            add(1, x + 120.f, 75.f);

        return 150.f;
    }

    float generateWave(float x, float d) {
        add(1, x, 105.f);

        if (d > 0.4f)
            add(1, x + 60.f, 165.f);

        if (chance(0.5f))
            add(1, x + 120.f, 75.f);

        return 150.f;
    }

    float generateRobot(float x, float d) {
        spike(x);

        if (chance(0.5f))
            add(1, x + 60.f, 75.f);

        if (d > 0.5f && chance(0.35f))
            spike(x + 120.f);

        return 150.f;
    }

    float generateSpider(float x, float d) {
        add(1, x, 75.f);

        if (chance(0.5f))
            spike(x + 90.f);

        if (d > 0.5f)
            add(1, x + 150.f, 105.f);

        return 180.f;
    }

    float generateModeObstacle(GameMode mode, float x, float d) {
        switch (mode) {
            case GameMode::Cube:
                return generateCube(x, d);
            case GameMode::Ship:
                return generateShip(x, d);
            case GameMode::Ball:
                return generateBall(x, d);
            case GameMode::UFO:
                return generateUFO(x, d);
            case GameMode::Wave:
                return generateWave(x, d);
            case GameMode::Robot:
                return generateRobot(x, d);
            case GameMode::Spider:
                return generateSpider(x, d);
        }

        return 30.f;
    }

    void generateSection(
        GameMode mode,
        float sectionX,
        float d
    ) {
        float x = snap(sectionX + 120.f);

        // Marge avant le prochain portail.
        float endX = sectionX + SECTION_LENGTH - 150.f;

        float prevWidth = 0.f;
        int safety = 0;

        while (safety++ < 150) {
            x = snap(x + modeGap(mode, d, prevWidth));

            // Place pour le groupe entier.
            if (x + MAX_GROUP_WIDTH >= endX)
                break;

            float width = generateModeObstacle(mode, x, d);

            x = snap(x + width);
            prevWidth = width;

            if (chance(0.12f)) {
                x = snap(x + randomFloat(60.f, 150.f));
                prevWidth = 0.f;
            }
        }
    }

public:
    std::vector<GDObject> generate(int sections) {
        objects.clear();

        sections = std::clamp(sections, 2, 15);

        constexpr float startX = 600.f;

        for (int i = 0; i < sections; i++) {
            float sectionX = startX + i * SECTION_LENGTH;
            float d = difficulty(i, sections);

            GameMode mode = MODES[i % MODE_COUNT].mode;

            portal(mode, sectionX);
            generateSection(mode, sectionX, d);
        }

        // Pas de blocs de sol : GD possède son propre sol.
        return objects;
    }
};

// ============================================================
// STRUCTURES FWC ET SYNC
// ============================================================

struct TimingAttempt {
    int clickFrame = -1;
    int deathFrame = -1;
    int survivalFrames = 0;
    float progressX = 0.f;
};

struct SyncAction {
    float musicTime = 0.f;
};

struct AudioPeak {
    float musicTime = 0.f;
    float level = 0.f;
};

static std::vector<SyncAction> g_syncActions;
static std::vector<AudioPeak> g_audioPeaks;

static std::vector<float> g_syncScores;
static std::vector<TimingAttempt> g_attempts;

static int g_currentFrame = 0;
static int g_lastClickFrame = -1;

static int g_bestSurvival = -1;
static int g_bestClickFrame = -1;

static float g_bestProgressX = 0.f;

static float g_previousAudioLevel = 0.f;
static float g_previousPreviousAudioLevel = 0.f;
static float g_previousMusicTime = 0.f;
static float g_lastPeakTime = -10.f;

static float g_lastKnownMusicTime = 0.f;

static bool g_clickRecorded = false;
static bool g_attemptAlive = false;
static bool g_attemptFinished = false;
static bool g_playSessionActive = false;
static bool g_meteringEnabled = false;

static std::mt19937 g_rng{std::random_device{}()};

// ============================================================
// HORLOGE MUSICALE
// ============================================================

// Lit la position de lecture du canal de la musique de fond.
// Si ça ne compile pas avec tes bindings, remplace par
// engine->getMusicTimeMS(canal) / 1000.f.

static float getMusicTimeSeconds() {
    auto engine = FMODAudioEngine::sharedEngine();

    if (!engine || !engine->m_backgroundMusicChannel)
        return g_lastKnownMusicTime;

    unsigned int posMs = 0;

    if (
        engine->m_backgroundMusicChannel->getPosition(
            &posMs,
            FMOD_TIMEUNIT_MS
        ) != FMOD_OK
    ) {
        return g_lastKnownMusicTime;
    }

    g_lastKnownMusicTime = float(posMs) / 1000.f;
    return g_lastKnownMusicTime;
}

// ============================================================
// PATHFINDER : CANDIDATS
// ============================================================

static int randomCandidate(int minFrame, int maxFrame) {
    if (maxFrame < minFrame)
        std::swap(minFrame, maxFrame);

    return std::uniform_int_distribution<int>(
        minFrame,
        maxFrame
    )(g_rng);
}

// Frame de clic à tester, comptée depuis le début de l'essai.
// Elle se base sur l'essai qui est allé le plus loin.

static int getNextCandidate() {
    if (g_bestClickFrame >= 0) {
        return randomCandidate(
            std::max(0, g_bestClickFrame - 20),
            g_bestClickFrame + 20
        );
    }

    return randomCandidate(1, 120);
}

// ============================================================
// AUDIO
// ============================================================

static float readAudioLevel() {
    auto engine = FMODAudioEngine::sharedEngine();

    if (!engine)
        return 0.f;

    if (!g_meteringEnabled) {
        engine->enableMetering();
        g_meteringEnabled = true;
    }

    float level = engine->getMeteringValue();

    if (!std::isfinite(level))
        return 0.f;

    return std::max(0.f, level);
}

static void sampleAudio() {
    float level = readAudioLevel();
    float musicTime = getMusicTimeSeconds();

    // Le pic candidat est l'échantillon précédent.
    bool localPeak =
        g_previousAudioLevel > g_previousPreviousAudioLevel &&
        g_previousAudioLevel >= level;

    bool strongEnough =
        g_previousAudioLevel > 0.015f;

    bool enoughDistance =
        g_previousMusicTime - g_lastPeakTime > 0.20f;

    if (localPeak && strongEnough && enoughDistance) {
        g_audioPeaks.push_back({
            g_previousMusicTime,
            g_previousAudioLevel
        });

        g_lastPeakTime = g_previousMusicTime;
    }

    g_previousPreviousAudioLevel = g_previousAudioLevel;
    g_previousAudioLevel = level;
    g_previousMusicTime = musicTime;
}

// ============================================================
// SCORE SYNC
// ============================================================

// Un clic ne peut être apparié qu'à un pic situé dans la
// tolérance, et chaque pic ne sert qu'une fois.
// Un clic hors tolérance vaut zéro et ne consomme aucun pic.
// Score final = moyenne du timing et de la couverture des pics.

static float calculateAttemptSyncScore() {
    if (g_syncActions.size() < 4)
        return -1.f;

    if (g_audioPeaks.size() < 3)
        return -1.f;

    constexpr float TOLERANCE = 0.15f;

    std::vector<bool> peakUsed(g_audioPeaks.size(), false);

    float timingTotal = 0.f;
    int matchedPeaks = 0;

    for (auto const& action : g_syncActions) {
        float bestDistance = 999999.f;
        int bestIndex = -1;

        for (int i = 0; i < (int)g_audioPeaks.size(); i++) {
            if (peakUsed[i])
                continue;

            float distance = std::abs(
                action.musicTime - g_audioPeaks[i].musicTime
            );

            if (distance < bestDistance) {
                bestDistance = distance;
                bestIndex = i;
            }
        }

        // Hors tolérance : 0 point, aucun pic consommé.
        if (bestIndex < 0 || bestDistance > TOLERANCE)
            continue;

        peakUsed[bestIndex] = true;
        matchedPeaks++;

        timingTotal += 10.f * (
            1.f - bestDistance / TOLERANCE
        );
    }

    // Tous les clics restent dans le dénominateur.
    float timingScore =
        timingTotal / float(g_syncActions.size());

    float coverageScore =
        10.f * float(matchedPeaks) /
        float(g_audioPeaks.size());

    float finalScore =
        (timingScore + coverageScore) / 2.f;

    return std::round(finalScore * 10.f) / 10.f;
}

// ============================================================
// FIN D'ESSAI
// ============================================================

static void finishSyncAttempt() {
    if (g_attemptFinished)
        return;

    g_attemptFinished = true;

    float score = calculateAttemptSyncScore();

    if (score >= 0.f) {
        g_syncScores.push_back(score);

        log::info("[SYNC] Essai : {:.1f}/10", score);
    }
    else {
        log::info(
            "[SYNC] Essai ignoré : données insuffisantes."
        );
    }

    g_syncActions.clear();
    g_audioPeaks.clear();

    g_previousAudioLevel = 0.f;
    g_previousPreviousAudioLevel = 0.f;
    g_previousMusicTime = 0.f;
    g_lastPeakTime = -10.f;
}

static float getAverageSyncScore() {
    if (g_syncScores.empty())
        return -1.f;

    float total = 0.f;

    for (float score : g_syncScores)
        total += score;

    return std::round(
        (total / float(g_syncScores.size())) * 10.f
    ) / 10.f;
}

// ============================================================
// ENREGISTREMENT FWC
// ============================================================

static void saveTimingAttempt(
    int deathFrame,
    float progressX
) {
    if (!g_clickRecorded || g_lastClickFrame < 0)
        return;

    TimingAttempt result;

    result.clickFrame = g_lastClickFrame;
    result.deathFrame = deathFrame;

    result.survivalFrames = std::max(
        0,
        deathFrame - g_lastClickFrame
    );

    result.progressX = progressX;

    g_attempts.push_back(result);

    // Meilleure survie : indépendante de la progression.
    if (result.survivalFrames > g_bestSurvival)
        g_bestSurvival = result.survivalFrames;

    // Meilleure progression : l'essai le plus avancé
    // donne le clic de référence.
    if (result.progressX > g_bestProgressX) {
        g_bestProgressX = result.progressX;
        g_bestClickFrame = result.clickFrame;
    }

    log::info(
        "[FWC] Clic {} | Fin {} | Survie {} | X {:.1f}",
        result.clickFrame,
        result.deathFrame,
        result.survivalFrames,
        result.progressX
    );
}

// ============================================================
// RESET
// ============================================================

static void resetAttempt() {
    g_currentFrame = 0;
    g_lastClickFrame = -1;

    g_clickRecorded = false;
    g_attemptAlive = true;
    g_attemptFinished = false;

    g_syncActions.clear();
    g_audioPeaks.clear();

    g_previousAudioLevel = 0.f;
    g_previousPreviousAudioLevel = 0.f;
    g_previousMusicTime = 0.f;
    g_lastPeakTime = -10.f;

    g_lastKnownMusicTime = 0.f;
}

static void resetLevelAnalysis() {
    g_attempts.clear();
    g_syncScores.clear();

    g_bestSurvival = -1;
    g_bestClickFrame = -1;
    g_bestProgressX = 0.f;

    resetAttempt();
}

// ============================================================
// RAPPORT (Markdown pour MDPopup)
// ============================================================

static std::string getAnalysisReport() {
    float sync = getAverageSyncScore();

    std::string syncText = sync < 0.f
        ? "Données insuffisantes"
        : fmt::format("{:.1f}/10", sync);

    std::string bestText =
        g_bestSurvival >= 0
        ? fmt::format("{} frames", g_bestSurvival)
        : "Aucun essai";

    std::string clickText =
        g_bestClickFrame >= 0
        ? fmt::format("{} frames", g_bestClickFrame)
        : "Aucun clic";

    return fmt::format(
        "### Sync\n"
        "- Moyenne : {}\n"
        "- Essais valides : {}\n\n"
        "### FWC\n"
        "- Essais : {}\n"
        "- Meilleure survie : {}\n"
        "- Clic de l'essai le plus avancé : {}\n"
        "- Progression X : {:.0f}\n",
        syncText,
        g_syncScores.size(),
        g_attempts.size(),
        bestText,
        clickText,
        g_bestProgressX
    );
}

// ============================================================
// PLAYLAYER
// ============================================================

class $modify(AIPlayLayer, PlayLayer) {

    bool init(
        GJGameLevel* level,
        bool useReplay,
        bool dontCreateObjects
    ) {
        if (!PlayLayer::init(
            level,
            useReplay,
            dontCreateObjects
        )) {
            return false;
        }

        g_playSessionActive = true;
        resetLevelAnalysis();

        auto menu = CCMenu::create();

        if (menu) {
            menu->setID("gd-ai-analysis-menu");
            menu->setPosition({0.f, 0.f});

            auto button = CCMenuItemSpriteExtra::create(
                ButtonSprite::create("AI"),
                this,
                menu_selector(AIPlayLayer::onShowAnalysis)
            );

            if (button) {
                auto winSize =
                    CCDirector::sharedDirector()->getWinSize();

                button->setPosition({
                    35.f,
                    winSize.height - 35.f
                });

                menu->addChild(button);
                this->addChild(menu, 9999);
            }
        }

        return true;
    }

    void onShowAnalysis(CCObject*) {
        MDPopup::create(
            "GD AI - Analyse",
            getAnalysisReport(),
            "OK"
        )->show();
    }

    void update(float dt) {
        PlayLayer::update(dt);

        if (!g_attemptAlive || !g_playSessionActive)
            return;

        g_currentFrame++;
        sampleAudio();
    }

    void destroyPlayer(
        PlayerObject* player,
        GameObject* object
    ) {
        if (
            player == m_player1 &&
            g_attemptAlive &&
            g_playSessionActive
        ) {
            finishSyncAttempt();

            g_attemptAlive = false;

            float progressX = player
                ? player->getPositionX()
                : 0.f;

            saveTimingAttempt(g_currentFrame, progressX);
        }

        PlayLayer::destroyPlayer(player, object);
    }

    // Une réussite compte aussi comme une fin d'essai.
    void levelComplete() {
        if (g_playSessionActive && g_attemptAlive) {
            finishSyncAttempt();

            g_attemptAlive = false;

            float progressX = m_player1
                ? m_player1->getPositionX()
                : 0.f;

            saveTimingAttempt(g_currentFrame, progressX);
        }

        PlayLayer::levelComplete();
    }

    void resetLevel() {
        PlayLayer::resetLevel();

        // Les notes des essais précédents sont conservées.
        resetAttempt();
    }

    void onQuit() {
        g_playSessionActive = false;
        g_attemptAlive = false;

        PlayLayer::onQuit();
    }
};

// ============================================================
// INPUT
// ============================================================

class $modify(AIGameLayer, GJBaseGameLayer) {

    void handleButton(
        bool down,
        int button,
        bool isPlayer1
    ) {
        if (
            down &&
            button == 1 &&
            isPlayer1 &&
            g_playSessionActive &&
            g_attemptAlive
        ) {
            g_lastClickFrame = g_currentFrame;
            g_clickRecorded = true;

            g_syncActions.push_back({
                getMusicTimeSeconds()
            });

            log::info(
                "[FWC] Clic frame {}",
                g_lastClickFrame
            );
        }

        GJBaseGameLayer::handleButton(
            down,
            button,
            isPlayer1
        );
    }
};

// ============================================================
// EDITOR UI
// ============================================================

class $modify(MyEditorUI, EditorUI) {

    void onGenerate(CCObject*) {
        auto editor = m_editorLayer;

        if (!editor)
            return;

        int sections = 6;

        if (auto mod = Mod::get()) {
            sections = mod->getSettingValue<int>("sections");
        }

        MultiModeGenerator generator;
        auto objects = generator.generate(sections);

        int created = 0;

        for (auto const& obj : objects) {
            auto result = editor->createObject(
                obj.id,
                CCPoint(obj.x, obj.y),
                false
            );

            if (result)
                created++;
        }

        FLAlertLayer::create(
            "GD AI Generator V9",
            fmt::format(
                "Génération terminée !\n\n"
                "Sections : {}\n"
                "Modes : {}\n"
                "Objets demandés : {}\n"
                "Objets créés : {}",
                sections,
                MODE_COUNT,
                objects.size(),
                created
            ).c_str(),
            "OK"
        )->show();
    }

    void onClearConfirmed() {
        auto editor = m_editorLayer;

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
                editor->removeObject(obj, false);
        }

        onGenerate(nullptr);
    }

    void onClearAndGenerate(CCObject*) {
        createQuickPopup(
            "Confirmation",
            "Cela va supprimer tous les objets du niveau "
            "avant de générer le nouveau parcours.\n\n"
            "As-tu sauvegardé une copie de ton niveau ?",
            "Annuler",
            "Continuer",
            [this](auto, bool confirmed) {
                if (confirmed)
                    this->onClearConfirmed();
            }
        );
    }

    void onShowPathfinder(CCObject*) {
        int candidate = getNextCandidate();

        float sync = getAverageSyncScore();

        std::string syncText = sync < 0.f
            ? "Données insuffisantes"
            : fmt::format("{:.1f}/10", sync);

        std::string bestText =
            g_bestSurvival >= 0
            ? fmt::format("{} frames", g_bestSurvival)
            : "Aucun essai";

        std::string clickText =
            g_bestClickFrame >= 0
            ? fmt::format("{} frames", g_bestClickFrame)
            : "Aucun clic";

        std::string report = fmt::format(
            "### FWC\n"
            "- Essais : {}\n"
            "- Meilleure survie : {}\n"
            "- Clic de l'essai le plus avancé : {}\n"
            "- Progression X : {:.0f}\n\n"
            "### Candidate\n"
            "- Frame de clic à tester : {}\n"
            "- Comptée depuis le début de l'essai\n\n"
            "### Sync\n"
            "- Moyenne : {}\n"
            "- Essais valides : {}\n\n"
            "La candidate doit être testée sur une vraie partie.",
            g_attempts.size(),
            bestText,
            clickText,
            g_bestProgressX,
            candidate,
            syncText,
            g_syncScores.size()
        );

        MDPopup::create(
            "Pathfinder / FWC",
            report,
            "OK"
        )->show();

        log::info(
            "[PATHFINDER] Candidate proposée : {}",
            candidate
        );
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
