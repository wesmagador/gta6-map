#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../sdk/inc/main.h"
#include "../sdk/inc/natives.h"
#include "../sdk/inc/types.h"

#include "map_data.h"
#include "map_overlay.h"

namespace {

HMODULE g_module = nullptr;
std::string g_baseDir;
std::string g_dataPath;
std::string g_iniPath;
std::string g_logPath;

vice_map::OverlaySharedState g_shared;
vice_map::MapOverlay g_overlay;

std::unordered_map<int, int> g_activeBlips; // markerIdx -> blipHandle
std::unordered_set<int> g_desiredSet;
uint32_t g_appliedFilterVer = 0;
float g_lastTargetPx = 0.0f;
float g_lastTargetPy = 0.0f;
bool g_hasComputedOnce = false;
bool g_dataLoaded = false;
int g_diagRemainingForBatch = 0;

void writeLog(const char* fmt, ...) {
    if (g_logPath.empty()) return;
    FILE* f = std::fopen(g_logPath.c_str(), "a");
    if (!f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::fprintf(f, "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fputc('\n', f);
    std::fclose(f);
}

std::string getModuleDir(HMODULE mod) {
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".";
    std::string p(buf, n);
    size_t pos = p.find_last_of("\\/");
    if (pos == std::string::npos) return ".";
    return p.substr(0, pos);
}

void removeAllActiveBlips() {
    for (auto& kv : g_activeBlips) {
        int h = kv.second;
        if (h != 0 && HUD::DOES_BLIP_EXIST(h)) {
            HUD::REMOVE_BLIP(reinterpret_cast<Any>(&h));
        }
    }
    g_activeBlips.clear();
    g_shared.activeBlipCount.store(0);
}

void syncBlipsStep(float px, float py) {
    if (!g_dataLoaded) return;

    uint32_t curVer = g_shared.desiredFilterVersion.load();
    bool needRecompute = !g_hasComputedOnce || (curVer != g_appliedFilterVer);

    float dx = px - g_lastTargetPx;
    float dy = py - g_lastTargetPy;
    float movedSq = dx * dx + dy * dy;

    float blipScale = 1.0f;
    int maxBlips = 120;
    int pinnedIdx = -1;
    uint32_t totalSel = 0;
    std::vector<int> nextTargets;

    {
        std::lock_guard<std::mutex> lock(g_shared.mu);
        maxBlips = g_shared.cfg.maxBlips;
        blipScale = g_shared.cfg.blipScale;
        pinnedIdx = g_shared.db.pinnedMarkerIdx;
        totalSel = g_shared.db.totalEnabledMarkers();
        if (!needRecompute && totalSel > static_cast<uint32_t>(maxBlips) && movedSq > (250.0f * 250.0f)) {
            needRecompute = true;
        }
        if (needRecompute) {
            nextTargets = g_shared.db.computeActiveBlipSet(px, py, static_cast<size_t>(maxBlips));
            if (curVer != g_appliedFilterVer) {
                g_diagRemainingForBatch = 5;
            }
            g_appliedFilterVer = curVer;
            g_lastTargetPx = px;
            g_lastTargetPy = py;
            g_hasComputedOnce = true;
        }
    }

    if (needRecompute) {
        g_desiredSet.clear();
        g_desiredSet.reserve(nextTargets.size());
        for (int mi : nextTargets) {
            g_desiredSet.insert(mi);
        }
    }

    // Aplicar remocoes e adicoes em lotes suaves (ate 32 operacoes por tick)
    int ops = 0;
    const int maxOpsPerTick = 32;

    for (auto it = g_activeBlips.begin(); it != g_activeBlips.end() && ops < maxOpsPerTick;) {
        if (g_desiredSet.find(it->first) == g_desiredSet.end()) {
            int h = it->second;
            if (h != 0 && HUD::DOES_BLIP_EXIST(h)) {
                HUD::REMOVE_BLIP(reinterpret_cast<Any>(&h));
            }
            it = g_activeBlips.erase(it);
            ++ops;
        } else {
            ++it;
        }
    }

    if (ops < maxOpsPerTick && !g_desiredSet.empty()) {
        std::lock_guard<std::mutex> lock(g_shared.mu);
        const auto& db = g_shared.db;
        for (int mi : g_desiredSet) {
            if (ops >= maxOpsPerTick) break;
            if (g_activeBlips.find(mi) != g_activeBlips.end()) continue;
            if (mi < 0 || mi >= static_cast<int>(db.markers.size())) continue;

            const auto& m = db.markers[mi];
            const auto& cat = db.categories[m.catIdx];
            bool isPinned = (mi == pinnedIdx);
            Hash style = isPinned ? static_cast<Hash>(0xFAAB68A9u) : static_cast<Hash>(cat.styleHash);
            int b = MAP::BLIP_ADD_FOR_COORDS(style, Vector3{m.x, m.y, m.z, 0.0f});
            if (b != 0) {
                if (cat.spriteHash != 0) {
                    HUD::SET_BLIP_SPRITE(b, static_cast<Hash>(cat.spriteHash), TRUE);
                }
                HUD::SET_BLIP_SCALE(b, isPinned ? std::max(blipScale * 1.35f, 1.25f) : blipScale);
                g_activeBlips[mi] = b;
            }
            if (g_diagRemainingForBatch > 0) {
                --g_diagRemainingForBatch;
                BOOL exists = (b != 0) ? HUD::DOES_BLIP_EXIST(b) : FALSE;
                Vector3 got{};
                if (b != 0 && exists) got = HUD::GET_BLIP_COORDS(b);
                writeLog("diag blip=%d exists=%d style=0x%08X sprite=0x%08X player=(%.1f,%.1f,%.1f) req=(%.1f,%.1f,%.1f) got=(%.1f,%.1f,%.1f)",
                         b, static_cast<int>(exists), static_cast<unsigned>(style), static_cast<unsigned>(cat.spriteHash),
                         px, py, g_shared.playerZ.load(),
                         m.x, m.y, m.z, got.x, got.y, got.z);
            }
            ++ops;
        }
    }

    g_shared.activeBlipCount.store(static_cast<int>(g_activeBlips.size()));
}

void scriptMain() {
    g_shared.scriptRunning.store(true);
    g_shared.lastScriptTickMs.store(GetTickCount64());
    g_shared.lastGameTimerAdvanceMs.store(GetTickCount64());

    MISC::SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE);

    bool notified = false;
    bool prevOpen = false;
    ULONGLONG startMs = GetTickCount64();

    while (!g_shared.shutdown.load()) {
        ULONGLONG now = GetTickCount64();
        g_shared.lastScriptTickMs.store(now);

        int gt = MISC::GET_GAME_TIMER();
        int prevGt = g_shared.lastGameTimer.load();
        if (gt != prevGt) {
            g_shared.lastGameTimer.store(gt);
            g_shared.lastGameTimerAdvanceMs.store(now);
        }

        Entity playerPed = PLAYER::PLAYER_PED_ID();
        float px = g_shared.playerX.load();
        float py = g_shared.playerY.load();
        if (playerPed.valid() && ENTITY::DOES_ENTITY_EXIST(playerPed)) {
            Vector3 pp = ENTITY::GET_ENTITY_COORDS(playerPed, TRUE);
            px = pp.x;
            py = pp.y;
            g_shared.playerX.store(pp.x);
            g_shared.playerY.store(pp.y);
            g_shared.playerZ.store(pp.z);

            if (!notified && (now - startMs) > 1500) {
                if (g_dataLoaded) {
                    showNotification("ViceMap carregado [F6 no Mapa]");
                } else {
                    showNotification("ViceMap: ViceMapData.bin nao encontrado!");
                }
                notified = true;
            }
        }

        bool open = g_shared.menuOpen.load();
        if (open && g_shared.searchFocused.load()) {
            blockGameInput(VH_BLOCK_KEYBOARD);
        }
        prevOpen = open;

        if (g_shared.focusPending.exchange(false)) {
            float fx = g_shared.focusX.load();
            float fy = g_shared.focusY.load();
            float fz = g_shared.focusZ.load();
            MAP::_SET_PAUSEMAP_COORDS_WITH_RADIUS(Vector3{fx, fy, fz, 0.0f}, 350.0f, TRUE);
        }

        syncBlipsStep(px, py);
        WAIT(0);
    }

    (void)prevOpen;
    removeAllActiveBlips();
    g_shared.scriptRunning.store(false);
}

void initPlugin() {
    g_baseDir = getModuleDir(g_module);
    g_dataPath = g_baseDir + "\\ViceMapData.bin";
    g_iniPath = g_baseDir + "\\ViceMap.ini";
    g_logPath = g_baseDir + "\\ViceMap.log";

    // Limpar log anterior
    if (FILE* f = std::fopen(g_logPath.c_str(), "w")) {
        std::fclose(f);
    }

    writeLog("ViceMap iniciando em: %s", g_baseDir.c_str());

    {
        std::lock_guard<std::mutex> lock(g_shared.mu);
        g_shared.iniPath = g_iniPath;
        if (g_shared.db.loadFromFile(g_dataPath)) {
            g_dataLoaded = true;
            writeLog("ViceMapData.bin carregado: %zu secoes, %zu grupos, %zu categorias, %zu marcadores",
                     g_shared.db.sections.size(),
                     g_shared.db.groups.size(),
                     g_shared.db.categories.size(),
                     g_shared.db.markers.size());
        } else {
            g_dataLoaded = false;
            writeLog("ERRO: falha ao carregar %s", g_dataPath.c_str());
        }

        if (!g_shared.db.loadSettingsAndFilters(g_iniPath, g_shared.cfg)) {
            g_shared.db.saveSettingsAndFilters(g_iniPath, g_shared.cfg);
            writeLog("ViceMap.ini criado com configuracoes padrao.");
        } else {
            writeLog("ViceMap.ini carregado (max_blips=%d, require_map_open=%d, ativos=%u)",
                     g_shared.cfg.maxBlips,
                     g_shared.cfg.requireMapOpen ? 1 : 0,
                     g_shared.db.totalEnabledMarkers());
        }
        g_shared.desiredFilterVersion.store(g_shared.db.filterVersion);
        if (g_shared.cfg.openByDefaultOnStart) {
            g_shared.menuOpen.store(true);
        }
    }

    g_overlay.start(&g_shared);
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*lpReserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_module = hModule;
        initPlugin();
        scriptRegister(hModule, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_shared.shutdown.store(true);
        g_overlay.stop();
        scriptUnregister(hModule);
    }
    return TRUE;
}
