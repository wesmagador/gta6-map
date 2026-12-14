#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

#include "map_data.h"

namespace vice_map {

struct OverlaySharedState {
    std::mutex mu;
    MapDatabase db;
    MapConfig cfg{};
    std::string iniPath;

    // Sincronizado pela fiber de script do jogo
    std::atomic<bool> shutdown{false};
    std::atomic<bool> menuOpen{false};
    std::atomic<bool> searchFocused{false};
    std::atomic<bool> scriptRunning{false};
    std::atomic<ULONGLONG> lastScriptTickMs{0};
    std::atomic<ULONGLONG> lastGameTimerAdvanceMs{0};
    std::atomic<int> lastGameTimer{-1};
    std::atomic<ULONGLONG> lastMapShortcutMs{0};

    std::atomic<float> playerX{0.0f};
    std::atomic<float> playerY{0.0f};
    std::atomic<float> playerZ{0.0f};
    std::atomic<int> activeBlipCount{0};
    std::atomic<uint32_t> desiredFilterVersion{0};
    std::atomic<uint32_t> appliedFilterVersion{0};
    std::atomic<bool> inVehicle{false};

    // Pedido para focar o mapa em um marcador clicado/selecionado
    std::atomic<bool> focusPending{false};
    std::atomic<float> focusX{0.0f};
    std::atomic<float> focusY{0.0f};
    std::atomic<float> focusZ{0.0f};
    std::string focusLabel;
};

class MapOverlay {
public:
    bool start(OverlaySharedState* state);
    void stop();
    HWND hwnd() const { return hwnd_.load(); }

private:
    static DWORD WINAPI threadProc(LPVOID param);
    void runLoop();

    OverlaySharedState* state_ = nullptr;
    HANDLE thread_ = nullptr;
    std::atomic<HWND> hwnd_{nullptr};
};

} // namespace vice_map
