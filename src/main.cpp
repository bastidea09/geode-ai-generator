#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <random>
#include <vector>
#include <string>

using namespace geode::prelude;

struct GDObject {
    int id;
    float x;
    float y;
};

struct Segment {
    std::string name;
    float length;
    std::vector<GDObject> objects;
    std::string theme = "mixed";
};

std::vector<Segment> createAllSegments() {
    std::vector<Segment> segs;

    Segment flat{"flat", 120.f, {}, "flat"};
    for (int i = 0; i < 4; i++)
        flat.objects.push_back({1, (float)(i * 30), 0.f});
    segs.push_back(flat);

    segs.push_back({"simple_jump", 180.f, {
        {1, 0.f, 0.f}, {8, 75.f, 15.f}, {1, 150.f, 0.f}
    }, "jump"});

    segs.push_back({"double_spike", 210.f, {
        {1, 0.f, 0.f}, {8, 60.f, 15.f}, {8, 105.f, 15.f}, {1, 180.f, 0.f}
    }, "jump"});

    segs.push_back({"stairs", 240.f, {
        {1, 0.f, 0.f}, {1, 60.f, 30.f}, {1, 120.f, 60.f}, {1, 180.f, 30.f}, {1, 210.f, 0.f}
    }, "platform"});

    segs.push_back({"orb_jump", 180.f, {
        {1, 0.f, 0.f}, {36, 75.f, 45.f}, {1, 150.f, 0.f}
    }, "orb"});

    segs.push_back({"ship_corridor", 420.f, {
        {13, 30.f, 45.f},
        {1, 90.f, 0.f}, {1, 90.f, 150.f},
        {8, 180.f, 15.f},
        {1, 240.f, 0.f}, {1, 240.f, 150.f},
        {12, 330.f, 45.f}
    }, "ship"});

    return segs;
}

std::vector<GDObject> generateComplexLevel(int numSections) {
    static std::mt19937 rng(std::random_device{}());
    auto allSegs = createAllSegments();
    std::vector<GDObject> result;
    float x = 0.f;

    for (int i = 0; i < 3; i++) {
        for (auto& o : allSegs[0].objects)
            result.push_back({o.id, o.x + x, o.y});
        x += allSegs[0].length;
    }

    std::vector<std::string> themes = {"jump", "orb", "platform", "ship", "mixed"};
    std::uniform_int_distribution<int> themeDist(0, (int)themes.size() - 1);
    std::uniform_int_distribution<int> countDist(3, 5);

    for (int s = 0; s < numSections; s++) {
        std::string theme = themes[themeDist(rng)];
        int count = countDist(rng);

        for (int i = 0; i < count; i++) {
            std::vector<Segment*> candidates;
            for (auto& seg : allSegs) {
                if (theme == "mixed" || seg.theme == theme || seg.theme == "flat")
                    candidates.push_back(&seg);
            }
            if (candidates.empty()) candidates.push_back(&allSegs[0]);

            std::uniform_int_distribution<int> candDist(0, (int)candidates.size() - 1);
            auto* seg = candidates[candDist(rng)];

            for (auto& o : seg->objects)
                result.push_back({o.id, o.x + x, o.y});
            x += seg->length + 10.f;
        }
    }

    for (int i = 0; i < 6; i++)
        result.push_back({1, x + i * 30.f, 0.f});

    return result;
}

class $modify(MyEditorUI, EditorUI) {
    void onGenerate(CCObject*) {
        auto editor = LevelEditorLayer::get();
        if (!editor) return;

        int sections = 6;
        auto mod = Mod::get();
        if (mod) {
            sections = mod->getSettingValue<int>("sections");
        }

        auto objects = generateComplexLevel(sections);

        for (auto& obj : objects) {
            editor->createObject(obj.id, CCPoint(obj.x, obj.y), true);
        }

        FLAlertLayer::create(
            "GD AI Generator",
            fmt::format("Niveau généré !\n{} objets placés.", objects.size()).c_str(),
            "OK"
        )->show();
    }

    void onClearAndGenerate(CCObject*) {
        auto editor = LevelEditorLayer::get();
        if (!editor) return;

        auto objs = editor->getAllObjects();
        if (objs) {
            std::vector<GameObject*> toRemove;
            for (auto* obj : CCArrayExt<GameObject*>(objs)) {
                if (obj) toRemove.push_back(obj);
            }
            for (auto* obj : toRemove) {
                editor->removeObject(obj, true);
            }
        }

        onGenerate(nullptr);
    }

    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        auto menu = CCMenu::create();
        menu->setID("ai-generator-menu");
        menu->setPosition({60.f, 80.f});

        auto genSpr = ButtonSprite::create("Générer IA");
        auto genBtn = CCMenuItemSpriteExtra::create(
            genSpr, this, menu_selector(MyEditorUI::onGenerate)
        );
        menu->addChild(genBtn);

        auto clearSpr = ButtonSprite::create("Clear + Générer");
        auto clearBtn = CCMenuItemSpriteExtra::create(
            clearSpr, this, menu_selector(MyEditorUI::onClearAndGenerate)
        );
        clearBtn->setPosition({0.f, -40.f});
        menu->addChild(clearBtn);

        this->addChild(menu, 100);
        return true;
    }
};
