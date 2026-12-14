#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "../src/map_data.h"

#define REQUIRE(cond)                                                               \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                   \
                      << " -> " << #cond << "\n";                                   \
            return 1;                                                               \
        }                                                                           \
    } while (0)

int main() {
    std::cout << "=== ViceMap Self-Test ===\n";

    // 1. Rejeitar arquivo invalido/inexistente
    {
        vice_map::MapDatabase bad;
        REQUIRE(!bad.loadFromFile("dist/_does_not_exist_.bin"));
        std::ofstream out("build/_corrupt_test.bin", std::ios::binary);
        out << "BAD1234567890";
        out.close();
        REQUIRE(!bad.loadFromFile("build/_corrupt_test.bin"));
        std::filesystem::remove("build/_corrupt_test.bin");
        std::cout << "[PASS] Corrupt and missing VMAP file rejection verified\n";
    }

    // 2. Carregar dist/ViceMapData.bin real
    vice_map::MapDatabase db;
    REQUIRE(db.loadFromFile("dist/ViceMapData.bin"));
    REQUIRE(db.sections.size() >= 6);
    REQUIRE(db.groups.size() >= 45);
    REQUIRE(db.categories.size() >= 400);
    REQUIRE(db.markers.size() > 16500);
    for (const auto& cat : db.categories) {
        bool validStyle = (cat.styleHash == 0xFAAB68A9u || cat.styleHash == 0xA0ED772Au ||
                           cat.styleHash == 0x318C617Cu || cat.styleHash == 0xDE4F6F5Cu ||
                           cat.styleHash == 0xEC972124u || cat.styleHash == 0x97B6F06Cu);
        REQUIRE(validStyle);
        REQUIRE(cat.spriteHash == 0u);
    }
    std::cout << "[PASS] Loaded real ViceMapData.bin ("
              << db.sections.size() << " sections, "
              << db.groups.size() << " groups, "
              << db.categories.size() << " categories, "
              << db.markers.size() << " markers)\n";

    // 3. Estado inicial / Mostrar todos / Ocultar todos / Toggle grupo & categoria
    REQUIRE(db.totalEnabledMarkers() == 0);
    db.setAll(true);
    REQUIRE(db.totalEnabledMarkers() == db.markers.size());
    db.setAll(false);
    REQUIRE(db.totalEnabledMarkers() == 0);

    db.setGroup(0, true);
    REQUIRE(db.countEnabledInGroup(0) == db.countTotalInGroup(0));
    db.toggleGroup(0);
    REQUIRE(db.countEnabledInGroup(0) == 0);

    db.toggleCategory(0);
    REQUIRE(db.catEnabled[0] == 1);
    db.toggleCategory(0);
    REQUIRE(db.catEnabled[0] == 0);
    std::cout << "[PASS] Filter state (show all, hide all, group/category toggle) verified\n";

    // 4. Busca com acentuacao PT-BR e ordenacao por distancia
    {
        auto hits = db.searchMarkers("exploracao", 0.0f, 0.0f, 30);
        REQUIRE(!hits.empty());
        for (size_t i = 1; i < hits.size(); ++i) {
            REQUIRE(hits[i - 1].distSq <= hits[i].distSq);
        }
        auto cardHits = db.searchMarkers("carta", -1000.0f, 1000.0f, 20);
        REQUIRE(!cardHits.empty());
        std::cout << "[PASS] Accent-insensitive PT-BR search (" << hits.size()
                  << " hits for 'exploracao') verified\n";
    }

    // 5. Prioridade de pinnedMarkerIdx e limite maxBlips por proximidade
    {
        db.setAll(true);
        int farPin = static_cast<int>(db.markers.size() - 1);
        db.setPinnedMarker(farPin);
        auto active = db.computeActiveBlipSet(0.0f, 0.0f, 100);
        REQUIRE(active.size() == 100);
        REQUIRE(active[0] == farPin);

        auto distSqToOrigin = [&](int idx) {
            const auto& m = db.markers[idx];
            return m.x * m.x + m.y * m.y;
        };
        for (size_t i = 2; i < active.size(); ++i) {
            REQUIRE(distSqToOrigin(active[i - 1]) <= distSqToOrigin(active[i]));
        }
        std::cout << "[PASS] Active blip cap + pinned marker + distance sorting verified\n";
    }

    // 6. Persistencia em INI (round-trip)
    {
        db.setAll(false);
        db.toggleCategory(1);
        db.toggleCategory(5);
        vice_map::MapConfig cfg{};
        cfg.maxBlips = 180;
        cfg.blipScale = 1.15f;
        cfg.requireMapOpen = false;
        cfg.autoCloseOnUnpause = false;
        cfg.mouseControl = true;
        cfg.allowOnFoot = false;

        std::string tmpIni = "build/_test_vicemap.ini";
        REQUIRE(db.saveSettingsAndFilters(tmpIni, cfg));

        vice_map::MapDatabase db2;
        REQUIRE(db2.loadFromFile("dist/ViceMapData.bin"));
        vice_map::MapConfig cfg2{};
        REQUIRE(db2.loadSettingsAndFilters(tmpIni, cfg2));
        REQUIRE(cfg2.maxBlips == 180);
        REQUIRE(cfg2.blipScale > 1.14f && cfg2.blipScale < 1.16f);
        REQUIRE(!cfg2.requireMapOpen);
        REQUIRE(!cfg2.autoCloseOnUnpause);
        REQUIRE(cfg2.mouseControl);
        REQUIRE(!cfg2.allowOnFoot);
        REQUIRE(db2.catEnabled[1] == 1);
        REQUIRE(db2.catEnabled[5] == 1);
        REQUIRE(db2.catEnabled[0] == 0);
        std::filesystem::remove(tmpIni);
        std::cout << "[PASS] INI persistence round-trip verified\n";
    }

    std::cout << "ALL VICEMAP TESTS PASSED!\n";
    return 0;
}
