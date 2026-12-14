#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace vice_map {

#pragma pack(push, 1)
struct VmapHeader {
    char magic[4];
    uint32_t version;
    uint32_t sectionCount;
    uint32_t groupCount;
    uint32_t categoryCount;
    uint32_t markerCount;
    uint32_t stringBytes;
};

struct SectionRec {
    uint32_t keyOff;
    uint32_t nameOff;
    uint32_t grpStart;
    uint32_t grpCount;
    uint32_t colorRgb;
};

struct GroupRec {
    uint32_t keyOff;
    uint32_t nameOff;
    uint32_t secIdx;
    uint32_t catStart;
    uint32_t catCount;
    uint32_t colorRgb;
};

struct CategoryRec {
    uint32_t keyOff;
    uint32_t nameOff;
    uint32_t grpIdx;
    uint32_t mkrStart;
    uint32_t mkrCount;
    uint32_t styleHash;
    uint32_t spriteHash;
    uint32_t colorRgb;
};

struct MarkerRec {
    float x;
    float y;
    float z;
    uint32_t nameOff;
    uint32_t catIdx;
};
#pragma pack(pop)

static_assert(sizeof(VmapHeader) == 28, "VmapHeader must be 28 bytes");
static_assert(sizeof(SectionRec) == 20, "SectionRec must be 20 bytes");
static_assert(sizeof(GroupRec) == 24, "GroupRec must be 24 bytes");
static_assert(sizeof(CategoryRec) == 32, "CategoryRec must be 32 bytes");
static_assert(sizeof(MarkerRec) == 20, "MarkerRec must be 20 bytes");

struct SearchHit {
    int markerIdx;
    float distSq;
};

struct MapConfig {
    int maxBlips = 120;
    float blipScale = 1.35f;
    bool requireMapOpen = true;
    bool autoCloseOnUnpause = true;
    bool openByDefaultOnStart = false;
    bool mouseControl = false;
    bool allowOnFoot = true;
};

inline std::string normalizeSearchAscii(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    const unsigned char* s = reinterpret_cast<const unsigned char*>(utf8.data());
    size_t n = utf8.size();
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = s[i];
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            continue;
        }
        // UTF-8 Latin-1 Supplement (0xC3 xx)
        if (c == 0xC3 && i + 1 < n) {
            unsigned char d = s[i + 1];
            ++i;
            if (d >= 0x80 && d <= 0x85) { out.push_back('a'); continue; } // A-grave..A-ring
            if (d >= 0xA0 && d <= 0xA5) { out.push_back('a'); continue; } // a-grave..a-ring
            if (d == 0x87 || d == 0xA7) { out.push_back('c'); continue; } // C/c cedilla
            if (d >= 0x88 && d <= 0x8B) { out.push_back('e'); continue; } // E-grave..E-diaeresis
            if (d >= 0xA8 && d <= 0xAB) { out.push_back('e'); continue; }
            if (d >= 0x8C && d <= 0x8F) { out.push_back('i'); continue; }
            if (d >= 0xAC && d <= 0xAF) { out.push_back('i'); continue; }
            if (d == 0x91 || d == 0xB1) { out.push_back('n'); continue; }
            if (d >= 0x92 && d <= 0x96) { out.push_back('o'); continue; }
            if (d >= 0xB2 && d <= 0xB6) { out.push_back('o'); continue; }
            if (d >= 0x99 && d <= 0x9C) { out.push_back('u'); continue; }
            if (d >= 0xB9 && d <= 0xBC) { out.push_back('u'); continue; }
            if (d == 0x9D || d == 0xBD || d == 0xBF) { out.push_back('y'); continue; }
        }
        // Skip multi-byte non-Latin1 continuation cleanly or fold unknown accents
        if ((c & 0xE0) == 0xC0 && i + 1 < n) { ++i; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < n) { i += 2; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < n) { i += 3; }
    }
    return out;
}

inline std::string trimCopy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

class MapDatabase {
public:
    std::vector<SectionRec> sections;
    std::vector<GroupRec> groups;
    std::vector<CategoryRec> categories;
    std::vector<MarkerRec> markers;
    std::vector<char> strings;

    std::vector<uint8_t> catEnabled;
    int pinnedMarkerIdx = -1;
    uint32_t filterVersion = 1;

    void clear() {
        sections.clear();
        groups.clear();
        categories.clear();
        markers.clear();
        strings.clear();
        catEnabled.clear();
        pinnedMarkerIdx = -1;
        ++filterVersion;
    }

    const char* strAt(uint32_t off) const {
        if (off >= strings.size()) return "";
        return strings.data() + off;
    }

    bool loadFromFile(const std::string& path) {
        clear();
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        std::streamsize sz = f.tellg();
        if (sz < static_cast<std::streamsize>(sizeof(VmapHeader))) return false;
        f.seekg(0, std::ios::beg);

        VmapHeader hdr{};
        if (!f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) return false;
        if (std::memcmp(hdr.magic, "VMAP", 4) != 0 || hdr.version != 1) return false;
        if (hdr.sectionCount > 1000 || hdr.groupCount > 5000 ||
            hdr.categoryCount > 50000 || hdr.markerCount > 2000000 ||
            hdr.stringBytes == 0 || hdr.stringBytes > 64 * 1024 * 1024) {
            return false;
        }

        const uint64_t expectedSize =
            sizeof(VmapHeader) +
            uint64_t(hdr.sectionCount) * sizeof(SectionRec) +
            uint64_t(hdr.groupCount) * sizeof(GroupRec) +
            uint64_t(hdr.categoryCount) * sizeof(CategoryRec) +
            uint64_t(hdr.markerCount) * sizeof(MarkerRec) +
            uint64_t(hdr.stringBytes);
        if (static_cast<uint64_t>(sz) != expectedSize) return false;

        sections.resize(hdr.sectionCount);
        groups.resize(hdr.groupCount);
        categories.resize(hdr.categoryCount);
        markers.resize(hdr.markerCount);
        strings.resize(hdr.stringBytes);

        auto readVec = [&](auto& vec) -> bool {
            if (vec.empty()) return true;
            return static_cast<bool>(f.read(reinterpret_cast<char*>(vec.data()),
                                            static_cast<std::streamsize>(vec.size() * sizeof(vec[0]))));
        };
        if (!readVec(sections) || !readVec(groups) || !readVec(categories) ||
            !readVec(markers) || !readVec(strings)) {
            clear();
            return false;
        }
        strings.back() = '\0';

        // Validate indices and offsets
        for (const auto& s : sections) {
            if (s.keyOff >= strings.size() || s.nameOff >= strings.size()) { clear(); return false; }
            if (uint64_t(s.grpStart) + s.grpCount > groups.size()) { clear(); return false; }
        }
        for (const auto& g : groups) {
            if (g.keyOff >= strings.size() || g.nameOff >= strings.size()) { clear(); return false; }
            if (g.secIdx >= sections.size()) { clear(); return false; }
            if (uint64_t(g.catStart) + g.catCount > categories.size()) { clear(); return false; }
        }
        for (const auto& c : categories) {
            if (c.keyOff >= strings.size() || c.nameOff >= strings.size()) { clear(); return false; }
            if (c.grpIdx >= groups.size()) { clear(); return false; }
            if (uint64_t(c.mkrStart) + c.mkrCount > markers.size()) { clear(); return false; }
        }
        for (const auto& m : markers) {
            if (m.nameOff >= strings.size() || m.catIdx >= categories.size()) { clear(); return false; }
        }

        catEnabled.assign(categories.size(), 0);
        ++filterVersion;
        return true;
    }

    void setAll(bool on) {
        std::fill(catEnabled.begin(), catEnabled.end(), on ? 1 : 0);
        ++filterVersion;
    }

    void setGroup(int grpIdx, bool on) {
        if (grpIdx < 0 || grpIdx >= static_cast<int>(groups.size())) return;
        const auto& g = groups[grpIdx];
        for (uint32_t i = 0; i < g.catCount; ++i) {
            catEnabled[g.catStart + i] = on ? 1 : 0;
        }
        ++filterVersion;
    }

    void toggleGroup(int grpIdx) {
        if (grpIdx < 0 || grpIdx >= static_cast<int>(groups.size())) return;
        bool anyEnabled = countEnabledCategoriesInGroup(grpIdx) > 0;
        setGroup(grpIdx, !anyEnabled);
    }

    void toggleCategory(int catIdx) {
        if (catIdx < 0 || catIdx >= static_cast<int>(categories.size())) return;
        catEnabled[catIdx] = catEnabled[catIdx] ? 0 : 1;
        ++filterVersion;
    }

    void setPinnedMarker(int markerIdx) {
        if (markerIdx < -1 || markerIdx >= static_cast<int>(markers.size())) return;
        pinnedMarkerIdx = markerIdx;
        ++filterVersion;
    }

    uint32_t countTotalInGroup(int grpIdx) const {
        if (grpIdx < 0 || grpIdx >= static_cast<int>(groups.size())) return 0;
        const auto& g = groups[grpIdx];
        uint32_t total = 0;
        for (uint32_t i = 0; i < g.catCount; ++i) {
            total += categories[g.catStart + i].mkrCount;
        }
        return total;
    }

    uint32_t countEnabledInGroup(int grpIdx) const {
        if (grpIdx < 0 || grpIdx >= static_cast<int>(groups.size())) return 0;
        const auto& g = groups[grpIdx];
        uint32_t total = 0;
        for (uint32_t i = 0; i < g.catCount; ++i) {
            uint32_t ci = g.catStart + i;
            if (catEnabled[ci]) total += categories[ci].mkrCount;
        }
        return total;
    }

    uint32_t countEnabledCategoriesInGroup(int grpIdx) const {
        if (grpIdx < 0 || grpIdx >= static_cast<int>(groups.size())) return 0;
        const auto& g = groups[grpIdx];
        uint32_t cnt = 0;
        for (uint32_t i = 0; i < g.catCount; ++i) {
            if (catEnabled[g.catStart + i]) ++cnt;
        }
        return cnt;
    }

    uint32_t totalEnabledMarkers() const {
        uint32_t total = 0;
        for (size_t i = 0; i < categories.size(); ++i) {
            if (catEnabled[i]) total += categories[i].mkrCount;
        }
        return total;
    }

    std::vector<SearchHit> searchMarkers(const std::string& queryUtf8,
                                         float px, float py,
                                         size_t limit) const {
        std::string needle = normalizeSearchAscii(trimCopy(queryUtf8));
        std::vector<SearchHit> hits;
        if (needle.empty()) return hits;

        // Cache normalized category and group match status to keep search instant across 17k+ points
        std::vector<uint8_t> catMatches(categories.size(), 0);
        for (size_t ci = 0; ci < categories.size(); ++ci) {
            const auto& c = categories[ci];
            std::string cNorm = normalizeSearchAscii(strAt(c.nameOff));
            std::string gNorm = normalizeSearchAscii(strAt(groups[c.grpIdx].nameOff));
            if (cNorm.find(needle) != std::string::npos ||
                gNorm.find(needle) != std::string::npos) {
                catMatches[ci] = 1;
            }
        }

        hits.reserve(256);
        for (size_t mi = 0; mi < markers.size(); ++mi) {
            const auto& m = markers[mi];
            bool match = catMatches[m.catIdx] != 0;
            if (!match) {
                std::string mNorm = normalizeSearchAscii(strAt(m.nameOff));
                match = (mNorm.find(needle) != std::string::npos);
            }
            if (match) {
                float dx = m.x - px;
                float dy = m.y - py;
                hits.push_back({static_cast<int>(mi), dx * dx + dy * dy});
            }
        }

        if (hits.size() > limit) {
            std::partial_sort(hits.begin(), hits.begin() + limit, hits.end(),
                              [](const SearchHit& a, const SearchHit& b) {
                                  return a.distSq < b.distSq;
                              });
            hits.resize(limit);
        } else {
            std::sort(hits.begin(), hits.end(),
                      [](const SearchHit& a, const SearchHit& b) {
                          return a.distSq < b.distSq;
                      });
        }
        return hits;
    }

    std::vector<int> computeActiveBlipSet(float px, float py, size_t maxBlips) const {
        std::vector<int> result;
        if (maxBlips == 0) return result;

        std::vector<SearchHit> candidates;
        candidates.reserve(1024);

        if (pinnedMarkerIdx >= 0 && pinnedMarkerIdx < static_cast<int>(markers.size())) {
            result.push_back(pinnedMarkerIdx);
        }

        if (result.size() >= maxBlips) return result;

        for (size_t ci = 0; ci < categories.size(); ++ci) {
            if (!catEnabled[ci]) continue;
            const auto& c = categories[ci];
            for (uint32_t j = 0; j < c.mkrCount; ++j) {
                int mi = static_cast<int>(c.mkrStart + j);
                if (mi == pinnedMarkerIdx) continue;
                const auto& m = markers[mi];
                float dx = m.x - px;
                float dy = m.y - py;
                candidates.push_back({mi, dx * dx + dy * dy});
            }
        }

        size_t remaining = maxBlips - result.size();
        if (candidates.size() > remaining) {
            std::partial_sort(candidates.begin(), candidates.begin() + remaining, candidates.end(),
                              [](const SearchHit& a, const SearchHit& b) {
                                  return a.distSq < b.distSq;
                              });
            candidates.resize(remaining);
        } else {
            std::sort(candidates.begin(), candidates.end(),
                      [](const SearchHit& a, const SearchHit& b) {
                          return a.distSq < b.distSq;
                      });
        }

        result.reserve(result.size() + candidates.size());
        for (const auto& h : candidates) {
            result.push_back(h.markerIdx);
        }
        return result;
    }

    bool loadSettingsAndFilters(const std::string& iniPath, MapConfig& cfg) {
        std::ifstream f(iniPath);
        if (!f) return false;

        std::unordered_map<std::string, size_t> keyToCat;
        keyToCat.reserve(categories.size());
        for (size_t i = 0; i < categories.size(); ++i) {
            keyToCat[strAt(categories[i].keyOff)] = i;
        }

        std::string line;
        std::string section;
        while (std::getline(f, line)) {
            line = trimCopy(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line.front() == '[' && line.back() == ']') {
                section = trimCopy(line.substr(1, line.size() - 2));
                continue;
            }
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trimCopy(line.substr(0, eq));
            std::string v = trimCopy(line.substr(eq + 1));

            if (section == "vicemap" || section == "settings") {
                if (k == "max_blips") {
                    int n = std::atoi(v.c_str());
                    cfg.maxBlips = std::clamp(n, 10, 600);
                } else if (k == "blip_scale") {
                    float s = static_cast<float>(std::atof(v.c_str()));
                    if (s >= 0.25f && s <= 2.5f) cfg.blipScale = s;
                } else if (k == "require_map_open") {
                    cfg.requireMapOpen = (std::atoi(v.c_str()) != 0);
                } else if (k == "auto_close_on_unpause") {
                    cfg.autoCloseOnUnpause = (std::atoi(v.c_str()) != 0);
                } else if (k == "open_by_default") {
                    cfg.openByDefaultOnStart = (std::atoi(v.c_str()) != 0);
                } else if (k == "mouse_control") {
                    cfg.mouseControl = (std::atoi(v.c_str()) != 0);
                } else if (k == "allow_on_foot") {
                    cfg.allowOnFoot = (std::atoi(v.c_str()) != 0);
                }
            } else if (section == "filters") {
                auto it = keyToCat.find(k);
                if (it != keyToCat.end()) {
                    catEnabled[it->second] = (std::atoi(v.c_str()) != 0) ? 1 : 0;
                }
            }
        }
        ++filterVersion;
        return true;
    }

    bool saveSettingsAndFilters(const std::string& iniPath, const MapConfig& cfg) const {
        std::ofstream f(iniPath, std::ios::trunc);
        if (!f) return false;

        f << "; ViceMap - Filtro Interativo para GTA VI (referencia: jeanropke/GTAVIMap)\n";
        f << "; Pressione F6 com o mapa/pause aberto para filtrar marcadores no mapa do jogo.\n\n";
        f << "[vicemap]\n";
        f << "; Limite maximo de blips simultaneos no mapa (prioriza sempre os mais proximos do jogador)\n";
        f << "max_blips=" << cfg.maxBlips << "\n";
        f << "; Tamanho dos icones no mapa (0.25 a 2.5)\n";
        f << "blip_scale=" << cfg.blipScale << "\n";
        f << "; 1 = F6 abre somente com mapa/pause aberto (evita conflito com ViceRadio); 0 = F6 abre em qualquer lugar\n";
        f << "require_map_open=" << (cfg.requireMapOpen ? 1 : 0) << "\n";
        f << "; 1 = fecha a barra lateral automaticamente ao sair do mapa\n";
        f << "auto_close_on_unpause=" << (cfg.autoCloseOnUnpause ? 1 : 0) << "\n";
        f << "open_by_default=" << (cfg.openByDefaultOnStart ? 1 : 0) << "\n";
        f << "; 0 = mouse passa direto para o mapa do jogo (sem conflito); 1 = permite clicar no menu\n";
        f << "mouse_control=" << (cfg.mouseControl ? 1 : 0) << "\n";
        f << "; 1 = F6 tambem abre a pe (aplica ao vivo sem pausar o jogo, zero conflito com ViceRadio no carro)\n";
        f << "allow_on_foot=" << (cfg.allowOnFoot ? 1 : 0) << "\n\n";
        f << "[filters]\n";
        for (size_t i = 0; i < categories.size(); ++i) {
            if (catEnabled[i]) {
                f << strAt(categories[i].keyOff) << "=1\n";
            }
        }
        return true;
    }
};

} // namespace vice_map
