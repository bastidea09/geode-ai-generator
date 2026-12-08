
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>

#include <random>
#include <vector>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

// ============================================================
// GD AI GENERATOR V2
// Générateur procédural spécialisé dans le mode Cube.
//
// Fonctionnalités :
// - Placement irrégulier des obstacles
// - Difficulté progressive
// - Groupes de pics de différentes tailles
// - Espacements variables
// - Zones de repos
// - Évite les enchaînements trop rapprochés
// - Génération aléatoire à chaque lancement
// ============================================================

struct GDObject {
    int id;
    float x;
    float y;
};

struct GeneratorConfig {
    int sections = 6;

    float startX = 600.f;
    float groundY = 0.f;

    float sectionLength = 900.f;

    float minGap = 115.f;
    float maxGap = 260.f;

    float difficulty = 0.5f;
};

class CubeGenerator {
private:
    std::mt19937 rng;

    std::vector<GDObject> objects;

    float randomFloat(float min, float max) {
        std::uniform_real_distribution<float> dist(min, max);
        return dist(rng);
    }

    int randomInt(int min, int max) {
        std::uniform_int_distribution<int> dist(min, max);
        return dist(rng);
    }

    bool chance(float probability) {
        return randomFloat(0.f, 1.f) < probability;
    }

    void addObject(int id, float x, float y) {
        objects.push_back({id, x, y});
    }

    // --------------------------------------------------------
    // Sol continu
    // --------------------------------------------------------

    void generateGround(float endX) {
        for (float x = 0.f; x <= endX; x += 30.f) {
            addObject(1, x, 0.f);
        }
    }

    // --------------------------------------------------------
    // Obstacles
    // ID 8 = Spike
    // --------------------------------------------------------

    void addSpike(float x) {
        addObject(8, x, 15.f);
    }

    void addSingleSpike(float x) {
        addSpike(x);
    }

    void addDoubleSpike(float x) {
        addSpike(x);
        addSpike(x + 30.f);
    }

    void addTripleSpike(float x) {
        addSpike(x);
        addSpike(x + 30.f);
        addSpike(x + 60.f);
    }

    void addSeparatedPair(float x) {
        addSpike(x);
        addSpike(x + 60.f);
    }

    // --------------------------------------------------------
    // Calcul de la difficulté
    // --------------------------------------------------------

    float calculateDifficulty(int section, int totalSections) {
        if (totalSections <= 1)
            return 0.5f;

        float progress =
            static_cast<float>(section) /
            static_cast<float>(totalSections - 1);

        // Progression progressive, sans difficulté maximale
        // dès le début.
        return 0.20f + progress * 0.65f;
    }

    // --------------------------------------------------------
    // Espacement entre les obstacles
    // --------------------------------------------------------

    float calculateGap(float difficulty) {
        float minGap = 145.f - difficulty * 35.f;
        float maxGap = 300.f - difficulty * 65.f;

        minGap = std::max(95.f, minGap);
        maxGap = std::max(minGap + 30.f, maxGap);

        float gap = randomFloat(minGap, maxGap);

        // Quelques espaces de repos plus importants.
        if (chance(0.17f)) {
            gap += randomFloat(80.f, 180.f);
        }

        return gap;
    }

    // --------------------------------------------------------
    // Choix du type d'obstacle
    // --------------------------------------------------------

    int chooseObstacle(float difficulty) {
        int roll = randomInt(0, 100);

        float tripleChance = difficulty * 12.f;
        float doubleChance = 25.f + difficulty * 18.f;
        float separatedChance = 15.f;

        if (roll < tripleChance)
            return 3;

        if (roll < tripleChance + doubleChance)
            return 2;

        if (roll < tripleChance + doubleChance + separatedChance)
            return 4;

        return 1;
    }

    // --------------------------------------------------------
    // Génération d'une section
    // --------------------------------------------------------

    float generateSection(
        float startX,
        float difficulty,
        int sectionIndex
    ) {
        float x = startX;

        float endX = startX + 900.f;

        int safetyCounter = 0;

        while (x < endX && safetyCounter < 100) {
            safetyCounter++;

            float gap = calculateGap(difficulty);

            x += gap;

            if (x >= endX)
                break;

            int obstacle = chooseObstacle(difficulty);

            // Évite les triples trop fréquents.
            if (obstacle == 3 && difficulty < 0.45f)
                obstacle = 2;

            switch (obstacle) {
                case 1:
                    addSingleSpike(x);
                    x += 30.f;
                    break;

                case 2:
                    addDoubleSpike(x);
                    x += 60.f;
                    break;

                case 3:
                    addTripleSpike(x);
                    x += 90.f;
                    break;

                case 4:
                    addSeparatedPair(x);
                    x += 90.f;
                    break;

                default:
                    addSingleSpike(x);
                    x += 30.f;
                    break;
            }

            // De temps en temps, on ajoute une vraie
            // zone de respiration.
            if (chance(0.12f)) {
                x += randomFloat(100.f, 180.f);
            }
        }

        return endX;
    }

public:
    CubeGenerator()
        : rng(std::random_device{}()) {
    }

    std::vector<GDObject> generate(int numSections) {
        objects.clear();

        numSections = std::max(2, std::min(15, numSections));

        GeneratorConfig config;
        config.sections = numSections;

        float startX = config.startX;

        // ----------------------------------------------------
        // Début tranquille
        // ----------------------------------------------------

        float introEnd = startX;

        // ----------------------------------------------------
        // Sections de difficulté progressive
        // ----------------------------------------------------

        for (int section = 0; section < numSections; section++) {
            float difficulty =
                calculateDifficulty(section, numSections);

            float sectionStart =
                startX + section * config.sectionLength;

            generateSection(
                sectionStart,
                difficulty,
                section
            );

            introEnd = sectionStart + config.sectionLength;
        }

        // ----------------------------------------------------
        // Fin du niveau : zone de repos
        // ----------------------------------------------------

        float endX = introEnd + 600.f;

        // ----------------------------------------------------
        // Création du sol
        // ----------------------------------------------------

        generateGround(endX);

        return objects;
    }
};

// ============================================================
// INTERFACE GEODE
// ============================================================

class $modify(MyEditorUI, EditorUI) {

    // --------------------------------------------------------
    // Générer le niveau
    // --------------------------------------------------------

    void onGenerate(CCObject*) {
        auto editor = LevelEditorLayer::get();

        if (!editor)
            return;

        int sections = 6;

        auto mod = Mod::get();

        if (mod) {
            sections = mod->getSettingValue<int>("sections");
        }

        CubeGenerator generator;

        auto objects = generator.generate(sections);

        int created = 0;

        for (auto& obj : objects) {
            auto result = editor->createObject(
                obj.id,
                CCPoint(obj.x, obj.y),
                true
            );

            if (result)
                created++;
        }

        FLAlertLayer::create(
            "GD AI Generator V2",
            fmt::format(
                "Génération terminée !\n\n"
                "Mode : Cube\n"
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

    // --------------------------------------------------------
    // Effacer puis générer
    // --------------------------------------------------------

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

            for (auto* obj : toRemove) {
                editor->removeObject(obj, true);
            }
        }

        onGenerate(nullptr);
    }

    // --------------------------------------------------------
    // Initialisation des boutons
    // --------------------------------------------------------

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor))
            return false;

        auto menu = CCMenu::create();

        menu->setID("ai-generator-menu");
        menu->setPosition({60.f, 80.f});

        auto genSpr = ButtonSprite::create("Générer IA");

        auto genBtn = CCMenuItemSpriteExtra::create(
            genSpr,
            this,
            menu_selector(MyEditorUI::onGenerate)
        );

        menu->addChild(genBtn);

        auto clearSpr = ButtonSprite::create(
            "Clear + Générer"
        );

        auto clearBtn = CCMenuItemSpriteExtra::create(
            clearSpr,
            this,
            menu_selector(MyEditorUI::onClearAndGenerate)
        );

        clearBtn->setPosition({0.f, -40.f});

        menu->addChild(clearBtn);

        this->addChild(menu, 100);

        return true;
    }
};
