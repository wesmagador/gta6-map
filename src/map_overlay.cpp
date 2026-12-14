#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "map_overlay.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <xinput.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace vice_map {
namespace {

enum HitKind : int {
    HIT_NONE = 0,
    HIT_CLOSE,
    HIT_SHOW_ALL,
    HIT_HIDE_ALL,
    HIT_SEARCH_BOX,
    HIT_SEARCH_CLEAR,
    HIT_BACK,
    HIT_GROUP_SHOW_ALL,
    HIT_GROUP_HIDE_ALL,
    HIT_SECTION_HEADER,
    HIT_GROUP_TOGGLE,
    HIT_GROUP_OPEN,
    HIT_CAT_TOGGLE,
    HIT_CAT_OPEN,
    HIT_MARKER_PIN,
    HIT_SCROLL_UP,
    HIT_SCROLL_DOWN,
    HIT_SCROLL_TRACK,
};

struct HitBox {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    int kind = HIT_NONE;
    int index = -1;
    int listPos = -1;

    bool contains(float px, float py) const {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

struct NavItem {
    int kind = HIT_NONE; // HIT_SECTION_HEADER, HIT_GROUP_OPEN, HIT_CAT_OPEN, HIT_MARKER_PIN
    int auxKind = HIT_NONE; // HIT_GROUP_TOGGLE / HIT_CAT_TOGGLE if applicable
    int index = -1;
    float rowY = 0.0f;
    float rowH = 0.0f;
};

struct OverlayUiState {
    OverlaySharedState* shared = nullptr;
    HWND hwnd = nullptr;
    HWND gameHwnd = nullptr;

    int width = 370;
    int height = 900;
    int posX = 0;
    int posY = 0;

    int viewLevel = 0; // 0 = secoes/grupos, 1 = subcategorias do grupo, 2 = marcadores da categoria
    int currentGroupIdx = -1;
    int currentCatIdx = -1;

    std::vector<uint8_t> secExpanded;
    std::string searchQuery;
    bool searchFocused = false;
    std::vector<SearchHit> cachedSearchHits;
    std::string lastSearchQueryComputed;
    float lastSearchPx = 0.0f;
    float lastSearchPy = 0.0f;

    float scrollPx = 0.0f;
    float maxScrollPx = 0.0f;
    float listTopY = 0.0f;
    float listBottomY = 0.0f;
    float scrollTrackY = 0.0f;
    float scrollTrackH = 0.0f;
    bool draggingScroll = false;

    int selectedListIdx = 0;
    int hoverKind = HIT_NONE;
    int hoverIndex = -1;
    float mouseX = -1.0f;
    float mouseY = -1.0f;

    std::vector<HitBox> hitBoxes;
    std::vector<NavItem> navItems;

    // Input edge tracking
    bool prevKeyDown[256]{};
    ULONGLONG keyHoldStart[256]{};
    ULONGLONG keyLastRepeat[256]{};
    WORD prevPadButtons = 0;
    ULONGLONG padHoldStart = 0;
    ULONGLONG padLastRepeat = 0;

    bool wasPausedWhenOpened = false;
    bool prevOpen = false;
    bool dirty = true;
    ULONGLONG lastDrawMs = 0;
};

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return std::string();
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

void popUtf8Back(std::string& s) {
    if (s.empty()) return;
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) {
        s.pop_back();
    }
    if (!s.empty()) s.pop_back();
}

std::string formatDistance(float distSq) {
    float d = std::sqrt(std::max(0.0f, distSq));
    char buf[32]{};
    if (d < 1000.0f) {
        std::snprintf(buf, sizeof(buf), "%.0f m", d);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f km", d / 1000.0f);
    }
    return buf;
}

struct EnumWinCtx {
    DWORD pid = 0;
    HWND overlay = nullptr;
    HWND best = nullptr;
    long bestArea = -1;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumWinCtx*>(lParam);
    if (hwnd == ctx->overlay) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return TRUE;
    long area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area > ctx->bestArea && (rc.right - rc.left) >= 400 && (rc.bottom - rc.top) >= 300) {
        ctx->bestArea = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

HWND findMainGameWindow(HWND overlayHwnd) {
    EnumWinCtx ctx{};
    ctx.pid = GetCurrentProcessId();
    ctx.overlay = overlayHwnd;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

void addRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = std::min(r * 2.0f, std::min(w, h));
    if (d <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void fillRoundRect(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Brush& br) {
    Gdiplus::GraphicsPath path;
    addRoundedRectPath(path, x, y, w, h, r);
    g.FillPath(&br, &path);
}

void drawRoundRect(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Pen& pen) {
    Gdiplus::GraphicsPath path;
    addRoundedRectPath(path, x, y, w, h, r);
    g.DrawPath(&pen, &path);
}

Gdiplus::Color rgbWithAlpha(uint32_t rgb, BYTE a = 255) {
    return Gdiplus::Color(a,
                          static_cast<BYTE>((rgb >> 16) & 0xFF),
                          static_cast<BYTE>((rgb >> 8) & 0xFF),
                          static_cast<BYTE>(rgb & 0xFF));
}

void ensureSectionsInit(OverlayUiState& ui) {
    if (!ui.shared) return;
    if (ui.secExpanded.size() != ui.shared->db.sections.size()) {
        ui.secExpanded.assign(ui.shared->db.sections.size(), 1);
        // Easter eggs e Veiculos comecam recolhidos igual ao site
        for (size_t i = 0; i < ui.shared->db.sections.size(); ++i) {
            const char* k = ui.shared->db.strAt(ui.shared->db.sections[i].keyOff);
            if (std::strcmp(k, "easter_eggs") == 0 || std::strcmp(k, "vehicles_cat") == 0) {
                ui.secExpanded[i] = 0;
            }
        }
    }
}

void saveFiltersLocked(OverlayUiState& ui) {
    if (!ui.shared || ui.shared->iniPath.empty()) return;
    ui.shared->db.saveSettingsAndFilters(ui.shared->iniPath, ui.shared->cfg);
    ui.shared->desiredFilterVersion.store(ui.shared->db.filterVersion);
}

void ensureSelectedVisible(OverlayUiState& ui) {
    if (ui.selectedListIdx < 0) ui.selectedListIdx = 0;
    if (ui.selectedListIdx >= static_cast<int>(ui.navItems.size())) {
        ui.selectedListIdx = std::max(0, static_cast<int>(ui.navItems.size()) - 1);
    }
    if (ui.navItems.empty()) return;
    const auto& it = ui.navItems[ui.selectedListIdx];
    float relTop = it.rowY;
    float relBot = it.rowY + it.rowH;
    float viewH = std::max(40.0f, ui.listBottomY - ui.listTopY);
    if (relTop < ui.scrollPx) {
        ui.scrollPx = std::max(0.0f, relTop - 4.0f);
    } else if (relBot > ui.scrollPx + viewH) {
        ui.scrollPx = std::min(ui.maxScrollPx, relBot - viewH + 6.0f);
    }
}

void performAction(OverlayUiState& ui, int kind, int index) {
    if (!ui.shared) return;
    std::lock_guard<std::mutex> lock(ui.shared->mu);
    auto& db = ui.shared->db;

    switch (kind) {
    case HIT_CLOSE:
        ui.shared->menuOpen.store(false);
        ui.searchFocused = false;
        break;
    case HIT_SHOW_ALL:
        db.setAll(true);
        saveFiltersLocked(ui);
        break;
    case HIT_HIDE_ALL:
        db.setAll(false);
        db.setPinnedMarker(-1);
        saveFiltersLocked(ui);
        break;
    case HIT_SEARCH_BOX:
        ui.searchFocused = true;
        break;
    case HIT_SEARCH_CLEAR:
        ui.searchQuery.clear();
        ui.lastSearchQueryComputed.clear();
        ui.cachedSearchHits.clear();
        ui.scrollPx = 0.0f;
        ui.selectedListIdx = 0;
        break;
    case HIT_BACK:
        if (!ui.searchQuery.empty()) {
            ui.searchQuery.clear();
            ui.searchFocused = false;
        } else if (ui.viewLevel == 2) {
            ui.viewLevel = 1;
            ui.currentCatIdx = -1;
        } else if (ui.viewLevel == 1) {
            ui.viewLevel = 0;
            ui.currentGroupIdx = -1;
        }
        ui.scrollPx = 0.0f;
        ui.selectedListIdx = 0;
        break;
    case HIT_GROUP_SHOW_ALL:
        if (ui.currentGroupIdx >= 0) {
            db.setGroup(ui.currentGroupIdx, true);
            saveFiltersLocked(ui);
        }
        break;
    case HIT_GROUP_HIDE_ALL:
        if (ui.currentGroupIdx >= 0) {
            db.setGroup(ui.currentGroupIdx, false);
            saveFiltersLocked(ui);
        }
        break;
    case HIT_SECTION_HEADER:
        ensureSectionsInit(ui);
        if (index >= 0 && index < static_cast<int>(ui.secExpanded.size())) {
            ui.secExpanded[index] = ui.secExpanded[index] ? 0 : 1;
        }
        break;
    case HIT_GROUP_TOGGLE:
        db.toggleGroup(index);
        saveFiltersLocked(ui);
        break;
    case HIT_GROUP_OPEN:
        if (index >= 0 && index < static_cast<int>(db.groups.size())) {
            ui.currentGroupIdx = index;
            ui.viewLevel = 1;
            ui.scrollPx = 0.0f;
            ui.selectedListIdx = 0;
            ui.searchFocused = false;
        }
        break;
    case HIT_CAT_TOGGLE:
        db.toggleCategory(index);
        saveFiltersLocked(ui);
        break;
    case HIT_CAT_OPEN:
        if (index >= 0 && index < static_cast<int>(db.categories.size())) {
            ui.currentCatIdx = index;
            ui.viewLevel = 2;
            ui.scrollPx = 0.0f;
            ui.selectedListIdx = 0;
            ui.searchFocused = false;
        }
        break;
    case HIT_MARKER_PIN:
        if (index >= 0 && index < static_cast<int>(db.markers.size())) {
            db.setPinnedMarker(index);
            const auto& m = db.markers[index];
            if (!db.catEnabled[m.catIdx]) {
                db.catEnabled[m.catIdx] = 1;
            }
            saveFiltersLocked(ui);
            ui.shared->focusX.store(m.x);
            ui.shared->focusY.store(m.y);
            ui.shared->focusZ.store(m.z);
            ui.shared->focusLabel = db.strAt(m.nameOff);
            ui.shared->focusPending.store(true);
        }
        break;
    case HIT_SCROLL_UP:
        ui.scrollPx = std::max(0.0f, ui.scrollPx - 120.0f);
        break;
    case HIT_SCROLL_DOWN:
        ui.scrollPx = std::min(ui.maxScrollPx, ui.scrollPx + 120.0f);
        break;
    default:
        break;
    }
    ui.dirty = true;
}

void renderOverlay(OverlayUiState& ui) {
    if (!ui.hwnd || !ui.shared) return;
    int W = ui.width;
    int H = ui.height;
    if (W < 240 || H < 300) return;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = W;
    bmi.bmiHeader.biHeight = -H; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        ui.hitBoxes.clear();
        ui.navItems.clear();

        // Fundo principal da barra lateral (estilo roxo escuro GTAVIMap)
        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(238, 22, 18, 32));
        g.FillRectangle(&bgBrush, 0, 0, W - 1, H);
        Gdiplus::Pen borderPen(Gdiplus::Color(255, 68, 52, 96), 1.5f);
        g.DrawLine(&borderPen, float(W - 1), 0.0f, float(W - 1), float(H));

        // 1. Banner Sunset GTA VI
        const float bannerH = 84.0f;
        Gdiplus::LinearGradientBrush sunset(
            Gdiplus::PointF(0.0f, 0.0f),
            Gdiplus::PointF(float(W), bannerH),
            Gdiplus::Color(255, 224, 92, 152),
            Gdiplus::Color(255, 76, 36, 112));
        Gdiplus::Color gradColors[3] = {
            Gdiplus::Color(255, 224, 94, 150),
            Gdiplus::Color(255, 252, 174, 118),
            Gdiplus::Color(255, 108, 52, 134),
        };
        Gdiplus::REAL gradPos[3] = {0.0f, 0.48f, 1.0f};
        sunset.SetInterpolationColors(gradColors, gradPos, 3);
        g.FillRectangle(&sunset, 0.0f, 0.0f, float(W - 1), bannerH);

        // Faixa sutil no pe do banner
        Gdiplus::LinearGradientBrush fadeBottom(
            Gdiplus::PointF(0.0f, bannerH - 22.0f),
            Gdiplus::PointF(0.0f, bannerH),
            Gdiplus::Color(0, 22, 18, 32),
            Gdiplus::Color(210, 22, 18, 32));
        g.FillRectangle(&fadeBottom, 0.0f, bannerH - 22.0f, float(W - 1), 22.0f);

        // Silhuetas estilizadas de palmeiras nas laterais do banner
        Gdiplus::Pen palmPen(Gdiplus::Color(150, 34, 16, 48), 2.4f);
        g.DrawBezier(&palmPen, 16.0f, bannerH, 24.0f, 52.0f, 34.0f, 30.0f, 44.0f, 18.0f);
        g.DrawBezier(&palmPen, 44.0f, 18.0f, 32.0f, 14.0f, 18.0f, 20.0f, 8.0f, 32.0f);
        g.DrawBezier(&palmPen, 44.0f, 18.0f, 56.0f, 12.0f, 68.0f, 18.0f, 76.0f, 30.0f);
        g.DrawBezier(&palmPen, float(W - 18), bannerH, float(W - 26), 52.0f, float(W - 36), 30.0f, float(W - 46), 18.0f);
        g.DrawBezier(&palmPen, float(W - 46), 18.0f, float(W - 32), 14.0f, float(W - 18), 20.0f, float(W - 10), 32.0f);
        g.DrawBezier(&palmPen, float(W - 46), 18.0f, float(W - 58), 12.0f, float(W - 70), 18.0f, float(W - 78), 30.0f);

        // Fontes
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font fontBannerLogo(&ff, 26.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontBannerSub(&ff, 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontSec(&ff, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontRow(&ff, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontSub(&ff, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fontSmall(&ff, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sfCenter.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sfLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::StringFormat sfRight;
        sfRight.SetAlignment(Gdiplus::StringAlignmentFar);
        sfRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfRight.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::SolidBrush softBr(Gdiplus::Color(255, 196, 186, 214));
        Gdiplus::SolidBrush dimBr(Gdiplus::Color(255, 134, 124, 154));
        Gdiplus::SolidBrush accentBr(Gdiplus::Color(255, 244, 114, 182));

        // Logo central "VI" + "MAPA INTERATIVO"
        Gdiplus::LinearGradientBrush viGrad(
            Gdiplus::PointF(0.0f, 10.0f),
            Gdiplus::PointF(0.0f, 48.0f),
            Gdiplus::Color(255, 255, 224, 196),
            Gdiplus::Color(255, 224, 110, 214));
        Gdiplus::SolidBrush shadowBr(Gdiplus::Color(170, 20, 10, 30));
        g.DrawString(L"VI", -1, &fontBannerLogo, Gdiplus::RectF(1.0f, 11.0f, float(W), 36.0f), &sfCenter, &shadowBr);
        g.DrawString(L"VI", -1, &fontBannerLogo, Gdiplus::RectF(0.0f, 10.0f, float(W), 36.0f), &sfCenter, &viGrad);
        g.DrawString(L"M A P A   I N T E R A T I V O", -1, &fontBannerSub, Gdiplus::RectF(0.0f, 48.0f, float(W), 22.0f), &sfCenter, &whiteBr);

        // Botao [X] canto superior esquerdo
        {
            float bx = 10.0f, by = 10.0f, bs = 26.0f;
            bool hov = (ui.hoverKind == HIT_CLOSE);
            Gdiplus::SolidBrush cbr(hov ? Gdiplus::Color(235, 220, 68, 112) : Gdiplus::Color(210, 22, 18, 32));
            fillRoundRect(g, bx, by, bs, bs, 6.0f, cbr);
            g.DrawString(L"X", -1, &fontRow, Gdiplus::RectF(bx, by, bs, bs), &sfCenter, &whiteBr);
            ui.hitBoxes.push_back({bx, by, bs, bs, HIT_CLOSE, 0, -1});
        }

        // 2. Botoes Mostrar todos / Ocultar todos
        float curY = bannerH + 8.0f;
        const float padX = 10.0f;
        const float btnGap = 8.0f;
        float halfW = (W - padX * 2.0f - btnGap) * 0.5f;
        const float btnH = 28.0f;

        {
            bool hovShow = (ui.hoverKind == HIT_SHOW_ALL);
            bool hovHide = (ui.hoverKind == HIT_HIDE_ALL);
            Gdiplus::SolidBrush b1(hovShow ? Gdiplus::Color(255, 58, 46, 86) : Gdiplus::Color(255, 34, 28, 50));
            Gdiplus::SolidBrush b2(hovHide ? Gdiplus::Color(255, 58, 46, 86) : Gdiplus::Color(255, 34, 28, 50));
            Gdiplus::Pen bp(Gdiplus::Color(255, 86, 68, 120), 1.0f);
            fillRoundRect(g, padX, curY, halfW, btnH, 4.0f, b1);
            drawRoundRect(g, padX, curY, halfW, btnH, 4.0f, bp);
            g.DrawString(L"Mostrar todos", -1, &fontSub, Gdiplus::RectF(padX, curY, halfW, btnH), &sfCenter, &whiteBr);
            ui.hitBoxes.push_back({padX, curY, halfW, btnH, HIT_SHOW_ALL, 0, -1});

            float x2 = padX + halfW + btnGap;
            fillRoundRect(g, x2, curY, halfW, btnH, 4.0f, b2);
            drawRoundRect(g, x2, curY, halfW, btnH, 4.0f, bp);
            g.DrawString(L"Ocultar todos", -1, &fontSub, Gdiplus::RectF(x2, curY, halfW, btnH), &sfCenter, &whiteBr);
            ui.hitBoxes.push_back({x2, curY, halfW, btnH, HIT_HIDE_ALL, 0, -1});
        }
        curY += btnH + 8.0f;

        // 3. Caixa de pesquisa
        {
            float sw = W - padX * 2.0f;
            float sh = 30.0f;
            Gdiplus::SolidBrush sb(Gdiplus::Color(255, 16, 13, 24));
            Gdiplus::Pen sp(ui.searchFocused ? Gdiplus::Color(255, 236, 98, 158) : Gdiplus::Color(255, 68, 55, 96),
                            ui.searchFocused ? 1.5f : 1.0f);
            fillRoundRect(g, padX, curY, sw, sh, 4.0f, sb);
            drawRoundRect(g, padX, curY, sw, sh, 4.0f, sp);

            float textRightPad = ui.searchQuery.empty() ? 8.0f : 30.0f;
            std::wstring wq = ui.searchQuery.empty() && !ui.searchFocused
                                  ? L"Pesquisar marcadores"
                                  : utf8ToWide(ui.searchQuery + (ui.searchFocused ? "|" : ""));
            g.DrawString(wq.c_str(), -1, &fontSub,
                         Gdiplus::RectF(padX + 10.0f, curY, sw - 10.0f - textRightPad, sh),
                         &sfLeft,
                         ui.searchQuery.empty() && !ui.searchFocused ? &dimBr : &whiteBr);
            ui.hitBoxes.push_back({padX, curY, sw - (ui.searchQuery.empty() ? 0.0f : 26.0f), sh, HIT_SEARCH_BOX, 0, -1});

            if (!ui.searchQuery.empty()) {
                float cx = padX + sw - 26.0f;
                g.DrawString(L"x", -1, &fontRow, Gdiplus::RectF(cx, curY, 22.0f, sh), &sfCenter, &softBr);
                ui.hitBoxes.push_back({cx, curY, 24.0f, sh, HIT_SEARCH_CLEAR, 0, -1});
            }
            curY += sh + 8.0f;
        }

        ULONGLONG drawNowMs = GetTickCount64();
        bool pendingSync = (ui.shared->desiredFilterVersion.load() != ui.shared->appliedFilterVersion.load());
        bool scriptPaused = (drawNowMs - ui.shared->lastScriptTickMs.load() > 350);
        if (pendingSync && scriptPaused) {
            float warnH = 34.0f;
            float ww = W - padX * 2.0f;
            Gdiplus::SolidBrush warnBg(Gdiplus::Color(240, 128, 72, 14));
            Gdiplus::Pen warnPen(Gdiplus::Color(255, 250, 204, 21), 1.2f);
            Gdiplus::SolidBrush warnTxt(Gdiplus::Color(255, 255, 245, 205));
            fillRoundRect(g, padX, curY, ww, warnH, 5.0f, warnBg);
            drawRoundRect(g, padX, curY, ww, warnH, 5.0f, warnPen);
            g.DrawString(L"PENDENTE: Feche o Mapa (R/Esc) e reabra para aplicar!", -1, &fontSmall,
                         Gdiplus::RectF(padX + 6.0f, curY, ww - 12.0f, warnH),
                         &sfCenter, &warnTxt);
            curY += warnH + 6.0f;
        }

        // Snapshot dos dados filtrados
        uint32_t totalSelected = 0;
        uint32_t totalAllMarkers = 0;
        int activeBlips = ui.shared->activeBlipCount.load();
        int maxBlips = 250;
        std::vector<SectionRec> secs;
        std::vector<GroupRec> grps;
        std::vector<CategoryRec> cats;
        std::vector<uint8_t> enabledCopy;
        std::vector<uint32_t> grpEnabledCnt;
        std::vector<uint32_t> grpTotalCnt;
        int pinnedIdx = -1;
        float px = ui.shared->playerX.load();
        float py = ui.shared->playerY.load();
        std::vector<std::string> secNames, grpNames, catNames;
        std::vector<std::pair<int, float>> level2Markers; // (markerIdx, distSq)
        std::vector<std::string> level2MarkerNames;
        std::vector<SearchHit> searchHits;

        {
            std::lock_guard<std::mutex> lock(ui.shared->mu);
            ensureSectionsInit(ui);
            auto& db = ui.shared->db;
            maxBlips = ui.shared->cfg.maxBlips;
            totalAllMarkers = static_cast<uint32_t>(db.markers.size());
            totalSelected = db.totalEnabledMarkers();
            pinnedIdx = db.pinnedMarkerIdx;
            secs = db.sections;
            grps = db.groups;
            cats = db.categories;
            enabledCopy = db.catEnabled;

            secNames.reserve(secs.size());
            for (const auto& s : secs) secNames.emplace_back(db.strAt(s.nameOff));
            grpNames.reserve(grps.size());
            grpEnabledCnt.resize(grps.size());
            grpTotalCnt.resize(grps.size());
            for (size_t gi = 0; gi < grps.size(); ++gi) {
                grpNames.emplace_back(db.strAt(grps[gi].nameOff));
                grpEnabledCnt[gi] = db.countEnabledInGroup(static_cast<int>(gi));
                grpTotalCnt[gi] = db.countTotalInGroup(static_cast<int>(gi));
            }
            catNames.reserve(cats.size());
            for (const auto& c : cats) catNames.emplace_back(db.strAt(c.nameOff));

            if (!ui.searchQuery.empty()) {
                if (ui.lastSearchQueryComputed != ui.searchQuery ||
                    std::fabs(ui.lastSearchPx - px) > 100.0f ||
                    std::fabs(ui.lastSearchPy - py) > 100.0f) {
                    ui.cachedSearchHits = db.searchMarkers(ui.searchQuery, px, py, 60);
                    ui.lastSearchQueryComputed = ui.searchQuery;
                    ui.lastSearchPx = px;
                    ui.lastSearchPy = py;
                }
                searchHits = ui.cachedSearchHits;
                level2MarkerNames.reserve(searchHits.size());
                for (const auto& h : searchHits) {
                    level2MarkerNames.emplace_back(db.strAt(db.markers[h.markerIdx].nameOff));
                }
            } else if (ui.viewLevel == 2 && ui.currentCatIdx >= 0 && ui.currentCatIdx < static_cast<int>(cats.size())) {
                const auto& c = cats[ui.currentCatIdx];
                level2Markers.reserve(c.mkrCount);
                for (uint32_t j = 0; j < c.mkrCount; ++j) {
                    int mi = static_cast<int>(c.mkrStart + j);
                    const auto& m = db.markers[mi];
                    float dx = m.x - px;
                    float dy = m.y - py;
                    level2Markers.push_back({mi, dx * dx + dy * dy});
                }
                std::sort(level2Markers.begin(), level2Markers.end(),
                          [](const auto& a, const auto& b) { return a.second < b.second; });
                level2MarkerNames.reserve(level2Markers.size());
                for (const auto& pr : level2Markers) {
                    level2MarkerNames.emplace_back(db.strAt(db.markers[pr.first].nameOff));
                }
            }
        }

        // 4. Barra contextual para Nivel 1, Nivel 2 ou Busca
        if (!ui.searchQuery.empty() || ui.viewLevel > 0) {
            float barH = 30.0f;
            Gdiplus::SolidBrush barBr(Gdiplus::Color(255, 36, 29, 54));
            g.FillRectangle(&barBr, 0.0f, curY, float(W - 1), barH);

            bool hovBack = (ui.hoverKind == HIT_BACK);
            Gdiplus::SolidBrush backBtn(hovBack ? Gdiplus::Color(255, 80, 62, 114) : Gdiplus::Color(255, 50, 40, 74));
            fillRoundRect(g, 8.0f, curY + 3.0f, 76.0f, barH - 6.0f, 4.0f, backBtn);
            g.DrawString(L"< VOLTAR", -1, &fontSmall, Gdiplus::RectF(8.0f, curY + 3.0f, 76.0f, barH - 6.0f), &sfCenter, &whiteBr);
            ui.hitBoxes.push_back({8.0f, curY + 3.0f, 76.0f, barH - 6.0f, HIT_BACK, 0, -1});

            std::wstring title;
            if (!ui.searchQuery.empty()) {
                char tb[64]{};
                std::snprintf(tb, sizeof(tb), "BUSCA (%zu)", searchHits.size());
                title = utf8ToWide(tb);
            } else if (ui.viewLevel == 1 && ui.currentGroupIdx >= 0 && ui.currentGroupIdx < static_cast<int>(grpNames.size())) {
                title = utf8ToWide(grpNames[ui.currentGroupIdx]);
            } else if (ui.viewLevel == 2 && ui.currentCatIdx >= 0 && ui.currentCatIdx < static_cast<int>(catNames.size())) {
                title = utf8ToWide(catNames[ui.currentCatIdx]);
            }
            g.DrawString(title.c_str(), -1, &fontRow, Gdiplus::RectF(92.0f, curY, float(W - 102), barH), &sfLeft, &whiteBr);
            curY += barH + 4.0f;

            if (ui.searchQuery.empty() && ui.viewLevel == 1) {
                float gh = 26.0f;
                Gdiplus::SolidBrush b1(ui.hoverKind == HIT_GROUP_SHOW_ALL ? Gdiplus::Color(255, 58, 46, 86) : Gdiplus::Color(255, 32, 26, 48));
                Gdiplus::SolidBrush b2(ui.hoverKind == HIT_GROUP_HIDE_ALL ? Gdiplus::Color(255, 58, 46, 86) : Gdiplus::Color(255, 32, 26, 48));
                Gdiplus::Pen bp(Gdiplus::Color(255, 80, 64, 112), 1.0f);
                fillRoundRect(g, padX, curY, halfW, gh, 4.0f, b1);
                drawRoundRect(g, padX, curY, halfW, gh, 4.0f, bp);
                g.DrawString(L"Mostrar grupo", -1, &fontSmall, Gdiplus::RectF(padX, curY, halfW, gh), &sfCenter, &whiteBr);
                ui.hitBoxes.push_back({padX, curY, halfW, gh, HIT_GROUP_SHOW_ALL, 0, -1});

                float x2 = padX + halfW + btnGap;
                fillRoundRect(g, x2, curY, halfW, gh, 4.0f, b2);
                drawRoundRect(g, x2, curY, halfW, gh, 4.0f, bp);
                g.DrawString(L"Ocultar grupo", -1, &fontSmall, Gdiplus::RectF(x2, curY, halfW, gh), &sfCenter, &whiteBr);
                ui.hitBoxes.push_back({x2, curY, halfW, gh, HIT_GROUP_HIDE_ALL, 0, -1});
                curY += gh + 6.0f;
            }
        }

        // 5. Area rolavel principal
        const float footerH = 68.0f;
        ui.listTopY = curY;
        ui.listBottomY = float(H) - footerH;
        float viewH = std::max(60.0f, ui.listBottomY - ui.listTopY);
        const float scrollW = 14.0f;
        const float contentW = float(W) - scrollW - 4.0f;

        Gdiplus::Region clipReg(Gdiplus::RectF(0.0f, ui.listTopY, contentW, viewH));
        g.SetClip(&clipReg);

        float contentY = 0.0f;
        auto drawRowBg = [&](float screenY, float rowH, int navPos, bool hovered, bool alt = false) {
            bool selected = (navPos == ui.selectedListIdx);
            if (selected) {
                Gdiplus::SolidBrush sel(Gdiplus::Color(255, 64, 46, 98));
                g.FillRectangle(&sel, 4.0f, screenY, contentW - 8.0f, rowH - 1.0f);
                Gdiplus::SolidBrush bar(Gdiplus::Color(255, 244, 114, 182));
                g.FillRectangle(&bar, 4.0f, screenY + 2.0f, 3.0f, rowH - 5.0f);
            } else if (hovered) {
                Gdiplus::SolidBrush hbr(Gdiplus::Color(255, 42, 34, 64));
                g.FillRectangle(&hbr, 4.0f, screenY, contentW - 8.0f, rowH - 1.0f);
            } else if (alt) {
                Gdiplus::SolidBrush abr(Gdiplus::Color(110, 32, 26, 48));
                g.FillRectangle(&abr, 4.0f, screenY, contentW - 8.0f, rowH - 1.0f);
            }
        };

        if (!ui.searchQuery.empty()) {
            const float rowH = 38.0f;
            for (size_t i = 0; i < searchHits.size(); ++i) {
                int mi = searchHits[i].markerIdx;
                const auto& m = ui.shared->db.markers[mi]; // vector structure unchanged after load
                const auto& cat = cats[m.catIdx];
                float screenY = ui.listTopY + contentY - ui.scrollPx;
                int navPos = static_cast<int>(ui.navItems.size());
                ui.navItems.push_back({HIT_MARKER_PIN, HIT_NONE, mi, contentY, rowH});

                if (screenY + rowH >= ui.listTopY && screenY <= ui.listBottomY) {
                    bool hov = (ui.hoverKind == HIT_MARKER_PIN && ui.hoverIndex == mi);
                    drawRowBg(screenY, rowH, navPos, hov, (i % 2) == 1);

                    Gdiplus::SolidBrush dotBr(rgbWithAlpha(cat.colorRgb, 235));
                    g.FillEllipse(&dotBr, 12.0f, screenY + 13.0f, 9.0f, 9.0f);

                    std::wstring wName = utf8ToWide((mi == pinnedIdx ? "* " : "") + level2MarkerNames[i]);
                    std::wstring wMeta = utf8ToWide(catNames[m.catIdx] + "  |  " + formatDistance(searchHits[i].distSq));
                    g.DrawString(wName.c_str(), -1, &fontRow,
                                 Gdiplus::RectF(28.0f, screenY + 2.0f, contentW - 36.0f, 18.0f),
                                 &sfLeft, mi == pinnedIdx ? &accentBr : &whiteBr);
                    g.DrawString(wMeta.c_str(), -1, &fontSmall,
                                 Gdiplus::RectF(28.0f, screenY + 20.0f, contentW - 36.0f, 15.0f),
                                 &sfLeft, &dimBr);

                    float cy1 = std::max(screenY, ui.listTopY);
                    float cy2 = std::min(screenY + rowH, ui.listBottomY);
                    if (cy2 > cy1) {
                        ui.hitBoxes.push_back({4.0f, cy1, contentW - 8.0f, cy2 - cy1, HIT_MARKER_PIN, mi, navPos});
                    }
                }
                contentY += rowH;
            }
            if (searchHits.empty()) {
                g.DrawString(L"Nenhum marcador encontrado.", -1, &fontSub,
                             Gdiplus::RectF(12.0f, ui.listTopY + 18.0f, contentW - 24.0f, 30.0f),
                             &sfCenter, &dimBr);
            }
        } else if (ui.viewLevel == 0) {
            Gdiplus::Pen secDiv(Gdiplus::Color(255, 62, 50, 88), 1.0f);
            for (size_t si = 0; si < secs.size(); ++si) {
                const auto& sec = secs[si];
                const float secH = 34.0f;
                float screenY = ui.listTopY + contentY - ui.scrollPx;
                int navPos = static_cast<int>(ui.navItems.size());
                ui.navItems.push_back({HIT_SECTION_HEADER, HIT_NONE, static_cast<int>(si), contentY, secH});

                if (screenY + secH >= ui.listTopY && screenY <= ui.listBottomY) {
                    bool hov = (ui.hoverKind == HIT_SECTION_HEADER && ui.hoverIndex == static_cast<int>(si));
                    bool sel = (navPos == ui.selectedListIdx);
                    Gdiplus::SolidBrush sbr(sel ? Gdiplus::Color(255, 58, 44, 88)
                                              : (hov ? Gdiplus::Color(255, 42, 34, 62) : Gdiplus::Color(255, 28, 22, 42)));
                    g.FillRectangle(&sbr, 4.0f, screenY, contentW - 8.0f, secH);
                    g.DrawLine(&secDiv, 8.0f, screenY + secH - 1.0f, contentW - 8.0f, screenY + secH - 1.0f);

                    std::wstring wSec = utf8ToWide(secNames[si]);
                    g.DrawString(wSec.c_str(), -1, &fontSec,
                                 Gdiplus::RectF(26.0f, screenY, contentW - 52.0f, secH),
                                 &sfCenter, &whiteBr);
                    g.DrawString(ui.secExpanded[si] ? L"v" : L">", -1, &fontRow,
                                 Gdiplus::RectF(contentW - 28.0f, screenY, 20.0f, secH),
                                 &sfCenter, &softBr);

                    float cy1 = std::max(screenY, ui.listTopY);
                    float cy2 = std::min(screenY + secH, ui.listBottomY);
                    if (cy2 > cy1) {
                        ui.hitBoxes.push_back({4.0f, cy1, contentW - 8.0f, cy2 - cy1, HIT_SECTION_HEADER, static_cast<int>(si), navPos});
                    }
                }
                contentY += secH;

                if (!ui.secExpanded[si]) continue;

                const float grpH = 31.0f;
                for (uint32_t gj = 0; gj < sec.grpCount; ++gj) {
                    int gi = static_cast<int>(sec.grpStart + gj);
                    uint32_t enCnt = grpEnabledCnt[gi];
                    uint32_t totCnt = grpTotalCnt[gi];
                    bool anyOn = (enCnt > 0);
                    float gy = ui.listTopY + contentY - ui.scrollPx;
                    int gNavPos = static_cast<int>(ui.navItems.size());
                    ui.navItems.push_back({HIT_GROUP_OPEN, HIT_GROUP_TOGGLE, gi, contentY, grpH});

                    if (gy + grpH >= ui.listTopY && gy <= ui.listBottomY) {
                        bool hovToggle = (ui.hoverKind == HIT_GROUP_TOGGLE && ui.hoverIndex == gi);
                        bool hovOpen = (ui.hoverKind == HIT_GROUP_OPEN && ui.hoverIndex == gi);
                        drawRowBg(gy, grpH, gNavPos, hovToggle || hovOpen);

                        // Caixinha / bolinha colorida para ligar/desligar todo o grupo
                        float chkX = 10.0f, chkY = gy + 7.0f, chkS = 16.0f;
                        Gdiplus::SolidBrush chkBg(anyOn ? rgbWithAlpha(grps[gi].colorRgb, 235)
                                                        : Gdiplus::Color(255, 42, 36, 58));
                        fillRoundRect(g, chkX, chkY, chkS, chkS, 4.0f, chkBg);
                        if (anyOn) {
                            Gdiplus::SolidBrush darkTxt(Gdiplus::Color(255, 16, 12, 24));
                            g.DrawString(L"v", -1, &fontSmall, Gdiplus::RectF(chkX, chkY - 1.0f, chkS, chkS), &sfCenter, &darkTxt);
                        } else {
                            Gdiplus::Pen cp(rgbWithAlpha(grps[gi].colorRgb, 150), 1.2f);
                            drawRoundRect(g, chkX, chkY, chkS, chkS, 4.0f, cp);
                        }

                        std::wstring wGrp = utf8ToWide(grpNames[gi]);
                        g.DrawString(wGrp.c_str(), -1, &fontRow,
                                     Gdiplus::RectF(34.0f, gy, contentW - 108.0f, grpH),
                                     &sfLeft, anyOn ? &whiteBr : &dimBr);

                        char cbuf[32]{};
                        if (enCnt > 0 && enCnt < totCnt) {
                            std::snprintf(cbuf, sizeof(cbuf), "%u/%u", enCnt, totCnt);
                        } else {
                            std::snprintf(cbuf, sizeof(cbuf), "%u", totCnt);
                        }
                        std::wstring wCnt = utf8ToWide(cbuf);
                        g.DrawString(wCnt.c_str(), -1, &fontSmall,
                                     Gdiplus::RectF(contentW - 76.0f, gy, 52.0f, grpH),
                                     &sfRight, anyOn ? &softBr : &dimBr);
                        g.DrawString(L">", -1, &fontRow,
                                     Gdiplus::RectF(contentW - 22.0f, gy, 18.0f, grpH),
                                     &sfCenter, &softBr);

                        float cy1 = std::max(gy, ui.listTopY);
                        float cy2 = std::min(gy + grpH, ui.listBottomY);
                        if (cy2 > cy1) {
                            ui.hitBoxes.push_back({4.0f, cy1, 28.0f, cy2 - cy1, HIT_GROUP_TOGGLE, gi, gNavPos});
                            ui.hitBoxes.push_back({32.0f, cy1, contentW - 36.0f, cy2 - cy1, HIT_GROUP_OPEN, gi, gNavPos});
                        }
                    }
                    contentY += grpH;
                }
            }
        } else if (ui.viewLevel == 1 && ui.currentGroupIdx >= 0 && ui.currentGroupIdx < static_cast<int>(grps.size())) {
            const auto& grp = grps[ui.currentGroupIdx];
            const float catH = 32.0f;
            for (uint32_t cj = 0; cj < grp.catCount; ++cj) {
                int ci = static_cast<int>(grp.catStart + cj);
                bool on = (enabledCopy[ci] != 0);
                float cy = ui.listTopY + contentY - ui.scrollPx;
                int cNavPos = static_cast<int>(ui.navItems.size());
                ui.navItems.push_back({HIT_CAT_OPEN, HIT_CAT_TOGGLE, ci, contentY, catH});

                if (cy + catH >= ui.listTopY && cy <= ui.listBottomY) {
                    bool hovT = (ui.hoverKind == HIT_CAT_TOGGLE && ui.hoverIndex == ci);
                    bool hovO = (ui.hoverKind == HIT_CAT_OPEN && ui.hoverIndex == ci);
                    drawRowBg(cy, catH, cNavPos, hovT || hovO, (cj % 2) == 1);

                    float chkX = 10.0f, chkY = cy + 8.0f, chkS = 16.0f;
                    Gdiplus::SolidBrush chkBg(on ? rgbWithAlpha(cats[ci].colorRgb, 235)
                                                 : Gdiplus::Color(255, 38, 32, 54));
                    fillRoundRect(g, chkX, chkY, chkS, chkS, 4.0f, chkBg);
                    if (!on) {
                        Gdiplus::Pen cp(Gdiplus::Color(255, 96, 84, 128), 1.2f);
                        drawRoundRect(g, chkX, chkY, chkS, chkS, 4.0f, cp);
                    } else {
                        Gdiplus::SolidBrush darkTxt(Gdiplus::Color(255, 16, 12, 24));
                        g.DrawString(L"v", -1, &fontSmall, Gdiplus::RectF(chkX, chkY - 1.0f, chkS, chkS), &sfCenter, &darkTxt);
                    }

                    std::wstring wCat = utf8ToWide(catNames[ci]);
                    g.DrawString(wCat.c_str(), -1, &fontSub,
                                 Gdiplus::RectF(34.0f, cy, contentW - 96.0f, catH),
                                 &sfLeft, on ? &whiteBr : &softBr);

                    char cbuf[24]{};
                    std::snprintf(cbuf, sizeof(cbuf), "%u", cats[ci].mkrCount);
                    std::wstring wCnt = utf8ToWide(cbuf);
                    g.DrawString(wCnt.c_str(), -1, &fontSmall,
                                 Gdiplus::RectF(contentW - 64.0f, cy, 40.0f, catH),
                                 &sfRight, &dimBr);
                    g.DrawString(L">", -1, &fontRow,
                                 Gdiplus::RectF(contentW - 22.0f, cy, 18.0f, catH),
                                 &sfCenter, &dimBr);

                    float cy1 = std::max(cy, ui.listTopY);
                    float cy2 = std::min(cy + catH, ui.listBottomY);
                    if (cy2 > cy1) {
                        ui.hitBoxes.push_back({4.0f, cy1, 28.0f, cy2 - cy1, HIT_CAT_TOGGLE, ci, cNavPos});
                        ui.hitBoxes.push_back({32.0f, cy1, contentW - 36.0f, cy2 - cy1, HIT_CAT_OPEN, ci, cNavPos});
                    }
                }
                contentY += catH;
            }
        } else if (ui.viewLevel == 2) {
            const float mH = 34.0f;
            for (size_t i = 0; i < level2Markers.size(); ++i) {
                int mi = level2Markers[i].first;
                float distSq = level2Markers[i].second;
                float my = ui.listTopY + contentY - ui.scrollPx;
                int mNavPos = static_cast<int>(ui.navItems.size());
                ui.navItems.push_back({HIT_MARKER_PIN, HIT_NONE, mi, contentY, mH});

                if (my + mH >= ui.listTopY && my <= ui.listBottomY) {
                    bool hov = (ui.hoverKind == HIT_MARKER_PIN && ui.hoverIndex == mi);
                    drawRowBg(my, mH, mNavPos, hov, (i % 2) == 1);

                    std::wstring wName = utf8ToWide((mi == pinnedIdx ? "* " : "") + level2MarkerNames[i]);
                    std::wstring wDist = utf8ToWide(formatDistance(distSq));
                    g.DrawString(wName.c_str(), -1, &fontSub,
                                 Gdiplus::RectF(12.0f, my, contentW - 86.0f, mH),
                                 &sfLeft, mi == pinnedIdx ? &accentBr : &whiteBr);
                    g.DrawString(wDist.c_str(), -1, &fontSmall,
                                 Gdiplus::RectF(contentW - 76.0f, my, 68.0f, mH),
                                 &sfRight, &softBr);

                    float cy1 = std::max(my, ui.listTopY);
                    float cy2 = std::min(my + mH, ui.listBottomY);
                    if (cy2 > cy1) {
                        ui.hitBoxes.push_back({4.0f, cy1, contentW - 8.0f, cy2 - cy1, HIT_MARKER_PIN, mi, mNavPos});
                    }
                }
                contentY += mH;
            }
        }

        g.ResetClip();
        ui.maxScrollPx = std::max(0.0f, contentY - viewH);
        ui.scrollPx = std::clamp(ui.scrollPx, 0.0f, ui.maxScrollPx);

        // 6. Scrollbar clicavel + setas de rolagem
        {
            float sx = float(W) - scrollW - 2.0f;
            float btnSz = 16.0f;
            Gdiplus::SolidBrush sbBtn(Gdiplus::Color(255, 36, 30, 52));
            fillRoundRect(g, sx, ui.listTopY, scrollW, btnSz, 3.0f, sbBtn);
            g.DrawString(L"^", -1, &fontSmall, Gdiplus::RectF(sx, ui.listTopY, scrollW, btnSz), &sfCenter, &softBr);
            ui.hitBoxes.push_back({sx - 2.0f, ui.listTopY, scrollW + 2.0f, btnSz, HIT_SCROLL_UP, 0, -1});

            fillRoundRect(g, sx, ui.listBottomY - btnSz, scrollW, btnSz, 3.0f, sbBtn);
            g.DrawString(L"v", -1, &fontSmall, Gdiplus::RectF(sx, ui.listBottomY - btnSz, scrollW, btnSz), &sfCenter, &softBr);
            ui.hitBoxes.push_back({sx - 2.0f, ui.listBottomY - btnSz, scrollW + 2.0f, btnSz, HIT_SCROLL_DOWN, 0, -1});

            ui.scrollTrackY = ui.listTopY + btnSz + 2.0f;
            ui.scrollTrackH = std::max(20.0f, ui.listBottomY - btnSz - 2.0f - ui.scrollTrackY);
            Gdiplus::SolidBrush trackBr(Gdiplus::Color(140, 20, 16, 30));
            fillRoundRect(g, sx + 3.0f, ui.scrollTrackY, scrollW - 6.0f, ui.scrollTrackH, 3.0f, trackBr);
            ui.hitBoxes.push_back({sx - 2.0f, ui.scrollTrackY, scrollW + 2.0f, ui.scrollTrackH, HIT_SCROLL_TRACK, 0, -1});

            if (ui.maxScrollPx > 1.0f) {
                float ratio = viewH / std::max(viewH, contentY);
                float thumbH = std::clamp(ui.scrollTrackH * ratio, 24.0f, ui.scrollTrackH);
                float thumbY = ui.scrollTrackY + (ui.scrollTrackH - thumbH) * (ui.scrollPx / ui.maxScrollPx);
                Gdiplus::SolidBrush thumbBr(Gdiplus::Color(220, 160, 128, 214));
                fillRoundRect(g, sx + 2.0f, thumbY, scrollW - 4.0f, thumbH, 3.0f, thumbBr);
            }
        }

        // 7. Rodape
        {
            float fy = ui.listBottomY;
            Gdiplus::SolidBrush fbr(Gdiplus::Color(255, 16, 13, 24));
            g.FillRectangle(&fbr, 0.0f, fy, float(W - 1), footerH);
            Gdiplus::Pen fpen(Gdiplus::Color(255, 62, 50, 88), 1.0f);
            g.DrawLine(&fpen, 0.0f, fy, float(W - 1), fy);

            char l1[128]{};
            if (pendingSync && scriptPaused) {
                std::snprintf(l1, sizeof(l1), "Pendente (feche/reabra o Mapa) | Filtrados: %u",
                              totalSelected);
            } else {
                std::snprintf(l1, sizeof(l1), "No mapa: %d/%d (OK) | Filtrados: %u / %u",
                              activeBlips, maxBlips, totalSelected, totalAllMarkers);
            }
            std::wstring wl1 = utf8ToWide(l1);
            Gdiplus::SolidBrush warnFootBr(Gdiplus::Color(255, 250, 204, 21));
            g.DrawString(wl1.c_str(), -1, &fontSmall,
                         Gdiplus::RectF(10.0f, fy + 5.0f, float(W - 20), 17.0f),
                         &sfLeft, (pendingSync && scriptPaused) ? &warnFootBr : &softBr);
            g.DrawString(L"Num8/2 (I/K): Mover | Num5 (O): Ativar | Num6/4 (L/J): Abrir/Voltar", -1, &fontSmall,
                         Gdiplus::RectF(10.0f, fy + 24.0f, float(W - 20), 17.0f),
                         &sfLeft, &dimBr);
            g.DrawString(L"Num+/- (Home/End): Todos/Nenhum | Num0 (U): Buscar | F6: Fechar", -1, &fontSmall,
                         Gdiplus::RectF(10.0f, fy + 43.0f, float(W - 20), 17.0f),
                         &sfLeft, &dimBr);
        }
    }

    // Enviar bitmap para janela layered via UpdateLayeredWindow
    POINT ptSrc{0, 0};
    POINT ptDst{ui.posX, ui.posY};
    SIZE szDst{W, H};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(ui.hwnd, screenDc, &ptDst, &szDst, memDc, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    ui.dirty = false;
    ui.lastDrawMs = GetTickCount64();
}

void updateHoverFromPoint(OverlayUiState& ui, float mx, float my) {
    int prevKind = ui.hoverKind;
    int prevIdx = ui.hoverIndex;
    ui.mouseX = mx;
    ui.mouseY = my;
    ui.hoverKind = HIT_NONE;
    ui.hoverIndex = -1;
    for (auto it = ui.hitBoxes.rbegin(); it != ui.hitBoxes.rend(); ++it) {
        if (it->contains(mx, my)) {
            ui.hoverKind = it->kind;
            ui.hoverIndex = it->index;
            if (it->listPos >= 0) {
                ui.selectedListIdx = it->listPos;
            }
            break;
        }
    }
    if (prevKind != ui.hoverKind || prevIdx != ui.hoverIndex) {
        ui.dirty = true;
    }
}

void scrollTrackToY(OverlayUiState& ui, float my) {
    if (ui.scrollTrackH <= 1.0f || ui.maxScrollPx <= 0.0f) return;
    float t = std::clamp((my - ui.scrollTrackY) / ui.scrollTrackH, 0.0f, 1.0f);
    ui.scrollPx = t * ui.maxScrollPx;
    ui.dirty = true;
}

LRESULT CALLBACK overlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ui = reinterpret_cast<OverlayUiState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ui = reinterpret_cast<OverlayUiState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));
        return TRUE;
    }
    if (!ui) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lParam)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lParam)));
        if (ui->draggingScroll) {
            scrollTrackToY(*ui, my);
        } else {
            updateHoverFromPoint(*ui, mx, my);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lParam)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lParam)));
        updateHoverFromPoint(*ui, mx, my);
        if (ui->hoverKind == HIT_SCROLL_TRACK) {
            ui->draggingScroll = true;
            SetCapture(hwnd);
            scrollTrackToY(*ui, my);
        } else if (ui->hoverKind != HIT_NONE) {
            if (ui->hoverKind != HIT_SEARCH_BOX) {
                ui->searchFocused = false;
            }
            performAction(*ui, ui->hoverKind, ui->hoverIndex);
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (ui->draggingScroll) {
            ui->draggingScroll = false;
            ReleaseCapture();
        }
        return 0;

    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        ui->scrollPx = std::clamp(ui->scrollPx - (delta / 120.0f) * 64.0f, 0.0f, ui->maxScrollPx);
        ui->dirty = true;
        return 0;
    }

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void handleKeyPressAction(OverlayUiState& ui, int vk) {
    if (!ui.shared) return;
    bool open = ui.shared->menuOpen.load();
    ULONGLONG now = GetTickCount64();

    bool isPaused = (now - ui.shared->lastGameTimerAdvanceMs.load() > 220) ||
                    (now - ui.shared->lastScriptTickMs.load() > 220);

    if (vk == VK_F6) {
        if (open) {
            ui.shared->menuOpen.store(false);
            ui.searchFocused = false;
            ui.shared->searchFocused.store(false);
            ui.dirty = true;
            return;
        }
        bool allowOnFoot = ui.shared->cfg.allowOnFoot && !ui.shared->inVehicle.load();
        bool canOpen = !ui.shared->cfg.requireMapOpen || isPaused || allowOnFoot;
        if (canOpen) {
            ui.wasPausedWhenOpened = isPaused;
            ui.shared->menuOpen.store(true);
            ui.dirty = true;
        }
        return;
    }

    if (!open) return;

    auto moveSelection = [&](int delta) {
        if (ui.navItems.empty()) return;
        int maxIdx = static_cast<int>(ui.navItems.size()) - 1;
        ui.selectedListIdx = std::clamp(ui.selectedListIdx + delta, 0, maxIdx);
        ensureSelectedVisible(ui);
        ui.dirty = true;
    };

    // Modo de digitacao na caixa de pesquisa
    if (ui.searchFocused) {
        if (vk == VK_NUMPAD0 || vk == VK_TAB) {
            ui.searchFocused = false;
            ui.shared->searchFocused.store(false);
            ui.dirty = true;
            return;
        }
        if (vk == VK_ESCAPE) {
            if (!ui.searchQuery.empty()) {
                performAction(ui, HIT_SEARCH_CLEAR, 0);
            }
            ui.searchFocused = false;
            ui.shared->searchFocused.store(false);
            ui.dirty = true;
            return;
        }
        if (vk == VK_NUMPAD8) { moveSelection(-1); return; }
        if (vk == VK_NUMPAD2) { moveSelection(1); return; }
        if (vk == VK_NUMPAD9 || vk == VK_PRIOR) { moveSelection(-8); return; }
        if (vk == VK_NUMPAD3 || vk == VK_NEXT) { moveSelection(8); return; }
        if ((vk == VK_NUMPAD5 || vk == VK_NUMPAD6 || vk == VK_RETURN) && !ui.navItems.empty()) {
            const auto& item = ui.navItems[ui.selectedListIdx];
            performAction(ui, item.kind, item.index);
            ui.shared->searchFocused.store(ui.searchFocused);
            return;
        }
        if (vk == VK_BACK) {
            popUtf8Back(ui.searchQuery);
            ui.scrollPx = 0.0f;
            ui.selectedListIdx = 0;
            ui.dirty = true;
            return;
        }
        if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) {
            return;
        }
        BYTE kbState[256]{};
        if (GetKeyboardState(kbState)) {
            if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) kbState[VK_SHIFT] = 0x80;
            WCHAR wbuf[8]{};
            UINT sc = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
            int rc = ToUnicode(static_cast<UINT>(vk), sc, kbState, wbuf, 8, 0);
            if (rc > 0 && wbuf[0] >= 32) {
                std::string ch = wideToUtf8(std::wstring(wbuf, rc));
                if (ui.searchQuery.size() + ch.size() <= 48) {
                    ui.searchQuery += ch;
                    ui.scrollPx = 0.0f;
                    ui.selectedListIdx = 0;
                    ui.dirty = true;
                }
            }
        }
        return;
    }

    // Ativar caixa de pesquisa sem conflitar com o mapa do jogo
    if (vk == VK_NUMPAD0 || vk == 'U' || vk == VK_OEM_2 || vk == VK_TAB) {
        ui.searchFocused = true;
        ui.shared->searchFocused.store(true);
        ui.dirty = true;
        return;
    }

    // Mostrar todos / Ocultar todos (ou grupo inteiro no nivel 1)
    if (vk == VK_ADD || vk == VK_HOME) {
        if (!ui.searchQuery.empty()) return;
        performAction(ui, ui.viewLevel == 1 ? HIT_GROUP_SHOW_ALL : HIT_SHOW_ALL, 0);
        return;
    }
    if (vk == VK_SUBTRACT || vk == VK_END) {
        if (!ui.searchQuery.empty()) return;
        performAction(ui, ui.viewLevel == 1 ? HIT_GROUP_HIDE_ALL : HIT_HIDE_ALL, 0);
        return;
    }

    // Navegacao dedicada (Numpad + I/K/J/L/O + PgUp/PgDn) — sem setas/Enter/Space/Esc do mapa!
    if (vk == VK_NUMPAD8 || vk == 'I') { moveSelection(-1); return; }
    if (vk == VK_NUMPAD2 || vk == 'K') { moveSelection(1); return; }
    if (vk == VK_NUMPAD9 || vk == VK_PRIOR) { moveSelection(-8); return; }
    if (vk == VK_NUMPAD3 || vk == VK_NEXT) { moveSelection(8); return; }

    if (vk == VK_NUMPAD4 || vk == 'J' || vk == VK_BACK) {
        if (!ui.searchQuery.empty() || ui.viewLevel > 0) {
            performAction(ui, HIT_BACK, 0);
        } else if (!ui.navItems.empty() && ui.selectedListIdx >= 0 && ui.selectedListIdx < static_cast<int>(ui.navItems.size())) {
            const auto& item = ui.navItems[ui.selectedListIdx];
            if (item.kind == HIT_SECTION_HEADER) {
                performAction(ui, HIT_SECTION_HEADER, item.index);
            }
        }
        return;
    }

    if (!ui.navItems.empty() && ui.selectedListIdx >= 0 && ui.selectedListIdx < static_cast<int>(ui.navItems.size())) {
        const auto& item = ui.navItems[ui.selectedListIdx];
        if (vk == VK_NUMPAD6 || vk == 'L') {
            performAction(ui, item.kind, item.index);
            return;
        }
        if (vk == VK_NUMPAD5 || vk == 'O') {
            if (item.auxKind != HIT_NONE) {
                performAction(ui, item.auxKind, item.index);
            } else {
                performAction(ui, item.kind, item.index);
            }
            return;
        }
    }
}

void pollInputs(OverlayUiState& ui) {
    HWND fg = GetForegroundWindow();
    if (!fg || (fg != ui.gameHwnd && fg != ui.hwnd)) {
        std::fill(std::begin(ui.prevKeyDown), std::end(ui.prevKeyDown), false);
        ui.prevPadButtons = 0;
        return;
    }

    ULONGLONG now = GetTickCount64();
    bool open = ui.shared->menuOpen.load();

    // Se fechado, apenas F6 importa (economiza CPU)
    int startVk = open ? 8 : VK_F6;
    int endVk = open ? 254 : VK_F6;
    for (int vk = startVk; vk <= endVk; ++vk) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON ||
            vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
            vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL) {
            continue;
        }
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (down && !ui.prevKeyDown[vk]) {
            ui.keyHoldStart[vk] = now;
            ui.keyLastRepeat[vk] = now;
            handleKeyPressAction(ui, vk);
        } else if (down && ui.prevKeyDown[vk] && open) {
            bool repeatable = (vk == VK_NUMPAD8 || vk == VK_NUMPAD2 ||
                               vk == VK_NUMPAD9 || vk == VK_NUMPAD3 ||
                               vk == 'I' || vk == 'K' ||
                               vk == VK_PRIOR || vk == VK_NEXT || vk == VK_BACK);
            if (repeatable && (now - ui.keyHoldStart[vk] >= 360) && (now - ui.keyLastRepeat[vk] >= 55)) {
                ui.keyLastRepeat[vk] = now;
                handleKeyPressAction(ui, vk);
            }
        }
        ui.prevKeyDown[vk] = down;
    }
}

void syncOverlayGeometry(OverlayUiState& ui) {
    if (!ui.gameHwnd || !IsWindow(ui.gameHwnd)) {
        ui.gameHwnd = findMainGameWindow(ui.hwnd);
    }
    if (!ui.gameHwnd) return;

    RECT rc{};
    if (!GetClientRect(ui.gameHwnd, &rc)) return;
    POINT tl{rc.left, rc.top};
    ClientToScreen(ui.gameHwnd, &tl);
    int gw = rc.right - rc.left;
    int gh = rc.bottom - rc.top;
    if (gw < 400 || gh < 300) return;

    int targetW = std::clamp(static_cast<int>(gw * 0.23f), 320, 410);
    int targetH = gh;
    if (ui.posX != tl.x || ui.posY != tl.y || ui.width != targetW || ui.height != targetH) {
        ui.posX = tl.x;
        ui.posY = tl.y;
        ui.width = targetW;
        ui.height = targetH;
        ui.dirty = true;
    }
}

} // namespace

DWORD WINAPI MapOverlay::threadProc(LPVOID param) {
    auto* self = reinterpret_cast<MapOverlay*>(param);
    self->runLoop();
    return 0;
}

bool MapOverlay::start(OverlaySharedState* state) {
    if (thread_) return true;
    state_ = state;
    thread_ = CreateThread(nullptr, 0, &MapOverlay::threadProc, this, 0, nullptr);
    return thread_ != nullptr;
}

void MapOverlay::stop() {
    if (state_) state_->shutdown.store(true);
    HWND h = hwnd_.load();
    if (h) {
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
    if (thread_) {
        WaitForSingleObject(thread_, 3000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
}

void MapOverlay::runLoop() {
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartupInput gdipIn;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gdipIn, nullptr) != Gdiplus::Ok) {
        return;
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = overlayWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ViceMapOverlayClass";
    RegisterClassExW(&wc);

    bool mouseControl = false;
    {
        std::lock_guard<std::mutex> lock(state_->mu);
        mouseControl = state_->cfg.mouseControl;
    }
    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                    (mouseControl ? 0 : WS_EX_TRANSPARENT);

    OverlayUiState ui{};
    ui.shared = state_;
    ui.hwnd = CreateWindowExW(
        exStyle,
        wc.lpszClassName,
        L"ViceMap",
        WS_POPUP,
        0, 0, 360, 800,
        nullptr, nullptr, hInst, &ui);
    hwnd_.store(ui.hwnd);

    while (!state_->shutdown.load()) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                state_->shutdown.store(true);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (state_->shutdown.load()) break;

        syncOverlayGeometry(ui);
        pollInputs(ui);

        bool open = state_->menuOpen.load();
        ULONGLONG now = GetTickCount64();

        // Auto-fechar quando despausar e sair do mapa
        if (open && state_->cfg.autoCloseOnUnpause && ui.wasPausedWhenOpened) {
            bool isPaused = (now - state_->lastGameTimerAdvanceMs.load() > 220) ||
                            (now - state_->lastScriptTickMs.load() > 220);
            if (!isPaused && state_->lastGameTimerAdvanceMs.load() > 0) {
                state_->menuOpen.store(false);
                ui.searchFocused = false;
                state_->searchFocused.store(false);
                open = false;
            }
        }

        // Apenas mostrar se o jogo ou overlay estiver em foco
        HWND fg = GetForegroundWindow();
        bool gameFocused = (fg == ui.gameHwnd || fg == ui.hwnd);
        bool shouldShow = open && gameFocused && ui.gameHwnd != nullptr;

        if (shouldShow != ui.prevOpen) {
            ShowWindow(ui.hwnd, shouldShow ? SW_SHOWNOACTIVATE : SW_HIDE);
            if (shouldShow) {
                SetWindowPos(ui.hwnd, HWND_TOPMOST, ui.posX, ui.posY, ui.width, ui.height,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW);
                ui.dirty = true;
            }
            ui.prevOpen = shouldShow;
        }

        if (shouldShow) {
            // Re-renderizar sob demanda ou a cada 500ms para manter distancia/blips atualizados
            if (ui.dirty || (now - ui.lastDrawMs >= 500)) {
                renderOverlay(ui);
            }
            Sleep(16);
        } else {
            Sleep(30);
        }
    }

    if (ui.hwnd) {
        DestroyWindow(ui.hwnd);
        hwnd_.store(nullptr);
    }
    UnregisterClassW(wc.lpszClassName, hInst);
    Gdiplus::GdiplusShutdown(gdipToken);
}

} // namespace vice_map
