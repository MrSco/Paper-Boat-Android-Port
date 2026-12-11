#include "StarRodConverter.h"
#include "ModManager.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <zip.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using nlohmann::json;
using nlohmann::ordered_json;

namespace StarRodConverter {

namespace {

static inline uint16_t ReadBE16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

static inline int16_t ReadBE16S(const uint8_t* p) {
    return static_cast<int16_t>(ReadBE16(p));
}

static inline uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

static inline int32_t ReadBE32S(const uint8_t* p) {
    return static_cast<int32_t>(ReadBE32(p));
}

static inline void WriteLE16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

static inline void WriteLE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

static inline void WriteLE64(uint8_t* p, uint64_t v) {
    WriteLE32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    WriteLE32(p + 4, static_cast<uint32_t>(v >> 32));
}

static inline void BSwap16Range(uint8_t* base, size_t size, size_t off, size_t count) {
    if (off + count * 2 > size) return;
    for (size_t i = 0; i < count; ++i) {
        std::swap(base[off + i * 2], base[off + i * 2 + 1]);
    }
}

static inline void BSwap32Range(uint8_t* base, size_t size, size_t off, size_t count) {
    if (off + count * 4 > size) return;
    for (size_t i = 0; i < count; ++i) {
        uint8_t* q = base + off + i * 4;
        std::swap(q[0], q[3]);
        std::swap(q[1], q[2]);
    }
}

static bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>* out, std::string* err) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        if (err) *err = "Could not open file: " + path.string();
        return false;
    }
    const auto sz = in.tellg();
    if (sz <= 0) {
        if (err) *err = "File is empty: " + path.string();
        return false;
    }
    out->resize(static_cast<size_t>(sz));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(out->data()), sz);
    return in.good() || in.eof();
}

static bool NormalizeN64Rom(std::vector<uint8_t>& rom, std::string* err) {
    if (rom.size() < 64) {
        if (err) *err = "ROM file is too small.";
        return false;
    }
    if (rom[0] == 0x80 && rom[1] == 0x37 && rom[2] == 0x12 && rom[3] == 0x40) {
        return true;
    }
    if (rom[0] == 0x37 && rom[1] == 0x80 && rom[2] == 0x40 && rom[3] == 0x12) {
        for (size_t i = 0; i + 1 < rom.size(); i += 2) {
            std::swap(rom[i], rom[i + 1]);
        }
        return true;
    }
    if (rom[0] == 0x40 && rom[1] == 0x12 && rom[2] == 0x37 && rom[3] == 0x80) {
        for (size_t i = 0; i + 3 < rom.size(); i += 4) {
            std::swap(rom[i], rom[i + 3]);
            std::swap(rom[i + 1], rom[i + 2]);
        }
        return true;
    }
    if (err) *err = "Unsupported N64 ROM header.";
    return false;
}

static bool DecompressYay0(const uint8_t* src, size_t srcSize, std::vector<uint8_t>* out) {
    if (srcSize < 16 || std::memcmp(src, "Yay0", 4) != 0) {
        return false;
    }
    const uint32_t uncompLen = ReadBE32(src + 4);
    const uint32_t linkOff = ReadBE32(src + 8);
    const uint32_t chunkOff = ReadBE32(src + 12);
    if (uncompLen > 128U * 1024U * 1024U || linkOff >= srcSize || chunkOff > srcSize) {
        return false;
    }
    out->resize(uncompLen);
    uint8_t* dst = out->data();
    size_t outPos = 0;
    size_t maskPos = 16;
    size_t linkPos = linkOff;
    size_t chunkPos = chunkOff;
    uint32_t mask = 0;
    int bits = 0;

    while (outPos < uncompLen) {
        if (bits == 0) {
            if (maskPos + 4 > srcSize) return false;
            mask = ReadBE32(src + maskPos);
            maskPos += 4;
            bits = 32;
        }
        if (mask & 0x80000000U) {
            if (chunkPos >= srcSize) return false;
            dst[outPos++] = src[chunkPos++];
        } else {
            if (linkPos + 2 > srcSize) return false;
            const uint16_t val = ReadBE16(src + linkPos);
            linkPos += 2;
            const size_t dist = (val & 0x0FFFU) + 1;
            size_t len = val >> 12;
            if (len == 0) {
                if (chunkPos >= srcSize) return false;
                len = static_cast<size_t>(src[chunkPos++]) + 0x12;
            } else {
                len += 2;
            }
            if (dist > outPos || outPos + len > uncompLen) return false;
            for (size_t k = 0; k < len; ++k) {
                dst[outPos] = dst[outPos - dist];
                ++outPos;
            }
        }
        mask <<= 1;
        --bits;
    }
    return true;
}

static bool ApplyPmsrMod(
    const std::vector<uint8_t>& vanillaRom,
    const std::vector<uint8_t>& modRaw,
    std::vector<uint8_t>* patchedOut,
    std::string* err
) {
    std::vector<uint8_t> decompressed;
    const uint8_t* payload = modRaw.data();
    size_t payloadSize = modRaw.size();
    if (payloadSize >= 4 && std::memcmp(payload, "Yay0", 4) == 0) {
        if (!DecompressYay0(payload, payloadSize, &decompressed)) {
            if (err) *err = "Failed to decompress Yay0 stream in .mod file.";
            return false;
        }
        payload = decompressed.data();
        payloadSize = decompressed.size();
    }
    if (payloadSize < 8 || std::memcmp(payload, "PMSR", 4) != 0) {
        if (err) *err = "Not a valid Star Rod (.mod) patch (missing PMSR header).";
        return false;
    }

    const uint32_t numRecords = ReadBE32(payload + 4);
    size_t pos = 8;
    size_t maxEnd = vanillaRom.size();
    for (uint32_t i = 0; i < numRecords; ++i) {
        if (pos + 8 > payloadSize) {
            if (err) *err = "Truncated PMSR record header.";
            return false;
        }
        const uint32_t off = ReadBE32(payload + pos);
        const uint32_t len = ReadBE32(payload + pos + 4);
        pos += 8;
        if (pos + len > payloadSize) {
            if (err) *err = "Truncated PMSR record payload.";
            return false;
        }
        if (static_cast<size_t>(off) + len > maxEnd) {
            maxEnd = static_cast<size_t>(off) + len;
        }
        pos += len;
    }

    const size_t alignedEnd = (maxEnd + 15U) & ~15U;
    patchedOut->assign(alignedEnd, 0);
    std::memcpy(patchedOut->data(), vanillaRom.data(), vanillaRom.size());

    pos = 8;
    for (uint32_t i = 0; i < numRecords; ++i) {
        const uint32_t off = ReadBE32(payload + pos);
        const uint32_t len = ReadBE32(payload + pos + 4);
        pos += 8;
        std::memcpy(patchedOut->data() + off, payload + pos, len);
        pos += len;
    }
    return true;
}

// ============================================================================
// libultraship O2R binary containers (OBLB / OTEX)
// ============================================================================
static std::vector<uint8_t> PackO2rBlob(const uint8_t* data, size_t size) {
    std::vector<uint8_t> out(64 + 4 + size, 0);
    out[0] = 0; // Endianness::Little
    out[1] = 1; // isCustom
    WriteLE32(out.data() + 4, 0x4F424C42U); // "OBLB"
    WriteLE32(out.data() + 8, 0);
    WriteLE64(out.data() + 12, 0xDEADBEEFDEADBEEFULL);
    WriteLE32(out.data() + 64, static_cast<uint32_t>(size));
    if (size > 0) {
        std::memcpy(out.data() + 68, data, size);
    }
    return out;
}

static std::vector<uint8_t> PackO2rTexture(uint32_t texType, uint32_t w, uint32_t h, const uint8_t* px, size_t size) {
    std::vector<uint8_t> out(64 + 16 + size, 0);
    out[0] = 0;
    out[1] = 1;
    WriteLE32(out.data() + 4, 0x4F544558U); // "OTEX"
    WriteLE32(out.data() + 8, 0);
    WriteLE64(out.data() + 12, 0xDEADBEEFDEADBEEFULL);
    WriteLE32(out.data() + 64, texType);
    WriteLE32(out.data() + 68, w);
    WriteLE32(out.data() + 72, h);
    WriteLE32(out.data() + 76, static_cast<uint32_t>(size));
    if (size > 0) {
        std::memcpy(out.data() + 80, px, size);
    }
    return out;
}

// ============================================================================
// Table diffs: gItemTable (0x062CE0) & gMoveTable (0x06A460)
// ============================================================================
static ordered_json DiffItemTable(const std::vector<uint8_t>& v, const std::vector<uint8_t>& p, int* outCount) {
    constexpr size_t kBase = 0x062CE0;
    constexpr size_t kCount = 365;
    constexpr size_t kStride = 0x20;
    ordered_json items = ordered_json::object();
    int count = 0;
    if (kBase + 3 * kStride <= v.size() && ReadBE16S(v.data() + kBase + 4) == 320 &&
        ReadBE16S(v.data() + kBase + kStride + 4) == 56) {
        for (size_t id = 0; id < kCount && kBase + (id + 1) * kStride <= p.size(); ++id) {
            const uint8_t* vp = v.data() + kBase + id * kStride;
            const uint8_t* pp = p.data() + kBase + id * kStride;
            ordered_json d = ordered_json::object();
            if (ReadBE32S(pp + 0) != ReadBE32S(vp + 0)) d["nameMsg"] = ReadBE32S(pp + 0);
            if (ReadBE16S(pp + 6) != ReadBE16S(vp + 6)) d["sortValue"] = ReadBE16S(pp + 6);
            if (ReadBE32S(pp + 8) != ReadBE32S(vp + 8)) d["targetFlags"] = ReadBE32S(pp + 8);
            if (ReadBE16S(pp + 12) != ReadBE16S(vp + 12)) d["sellValue"] = ReadBE16S(pp + 12);
            if (ReadBE32S(pp + 16) != ReadBE32S(vp + 16)) d["fullDescMsg"] = ReadBE32S(pp + 16);
            if (ReadBE32S(pp + 20) != ReadBE32S(vp + 20)) d["shortDescMsg"] = ReadBE32S(pp + 20);
            if (ReadBE16S(pp + 24) != ReadBE16S(vp + 24)) d["typeFlags"] = ReadBE16S(pp + 24);
            if (pp[26] != vp[26]) d["moveID"] = static_cast<int>(pp[26]);
            if (static_cast<int8_t>(pp[27]) != static_cast<int8_t>(vp[27])) d["potencyA"] = static_cast<int8_t>(pp[27]);
            if (static_cast<int8_t>(pp[28]) != static_cast<int8_t>(vp[28])) d["potencyB"] = static_cast<int8_t>(pp[28]);
            if (!d.empty()) {
                items[std::to_string(id)] = std::move(d);
                ++count;
            }
        }
    }
    *outCount = count;
    return ordered_json{ { "format", "paperboat-item-table" }, { "version", 1 }, { "items", std::move(items) } };
}

static ordered_json DiffMoveTable(const std::vector<uint8_t>& v, const std::vector<uint8_t>& p, int* outCount) {
    constexpr size_t kBase = 0x06A460;
    constexpr size_t kCount = 185;
    constexpr size_t kStride = 0x14;
    ordered_json moves = ordered_json::object();
    int count = 0;
    if (kBase + kStride <= v.size() && v[kBase + 19] == 0xFF) {
        for (size_t id = 0; id < kCount && kBase + (id + 1) * kStride <= p.size(); ++id) {
            const uint8_t* vp = v.data() + kBase + id * kStride;
            const uint8_t* pp = p.data() + kBase + id * kStride;
            ordered_json d = ordered_json::object();
            if (ReadBE32S(pp + 0) != ReadBE32S(vp + 0)) d["nameMsg"] = ReadBE32S(pp + 0);
            if (ReadBE32S(pp + 4) != ReadBE32S(vp + 4)) d["flags"] = ReadBE32S(pp + 4);
            if (ReadBE32S(pp + 8) != ReadBE32S(vp + 8)) d["shortDescMsg"] = ReadBE32S(pp + 8);
            if (ReadBE32S(pp + 12) != ReadBE32S(vp + 12)) d["fullDescMsg"] = ReadBE32S(pp + 12);
            if (static_cast<int8_t>(pp[16]) != static_cast<int8_t>(vp[16])) d["category"] = static_cast<int8_t>(pp[16]);
            if (static_cast<int8_t>(pp[17]) != static_cast<int8_t>(vp[17])) d["costFP"] = static_cast<int8_t>(pp[17]);
            if (static_cast<int8_t>(pp[18]) != static_cast<int8_t>(vp[18])) d["costBP"] = static_cast<int8_t>(pp[18]);
            if (pp[19] != vp[19]) d["actionTip"] = static_cast<int>(pp[19]);
            if (!d.empty()) {
                moves[std::to_string(id)] = std::move(d);
                ++count;
            }
        }
    }
    *outCount = count;
    return ordered_json{ { "format", "paperboat-move-table" }, { "version", 1 }, { "moves", std::move(moves) } };
}

// ============================================================================
// ActorBlueprint diff (auto-locates Star Rod's relocated gBattleAreas)
// ============================================================================
struct ActorStats {
    int maxHP = 0, level = 0, coinReward = 0, escapeChance = 0, powerBounceChance = 0;
    int airLiftChance = 0, hurricaneChance = 0, spookChance = 0, upAndAwayChance = 0, spinSmashReq = 0;
};

static size_t FindBattleAreasOffset(const std::vector<uint8_t>& rom) {
    constexpr uint32_t kVram = 0x80218000U;
    if (rom.size() > 0x02800000U) {
        for (size_t off = 0x02800000U; off + 0x20 * 5 < rom.size(); off += 4) {
            if (ReadBE32(rom.data() + off) == kVram) {
                bool ok = true;
                for (int k = 1; k < 5; ++k) {
                    if (ReadBE32(rom.data() + off + k * 0x20) != kVram) {
                        ok = false;
                        break;
                    }
                }
                if (ok && off >= 0x0C) return off - 0x0C;
            }
        }
    }
    return 0x070E30U;
}

static std::map<int, ActorStats> ParseActorsFromRom(const std::vector<uint8_t>& rom, size_t baseOff, int maxAreas) {
    std::map<int, ActorStats> out;
    for (int k = 0; k < maxAreas; ++k) {
        const size_t baOff = baseOff + static_cast<size_t>(k) * 0x20;
        if (baOff + 0x20 > rom.size()) break;
        const uint32_t ds = ReadBE32(rom.data() + baOff + 4);
        const uint32_t de = ReadBE32(rom.data() + baOff + 8);
        const uint32_t dd = ReadBE32(rom.data() + baOff + 12);
        const uint32_t btls = ReadBE32(rom.data() + baOff + 16);
        if (dd != 0x80218000U) break;
        if (ds == 0 || de <= ds || de > rom.size() || btls < dd || btls >= dd + (de - ds)) continue;

        size_t bo = ds + (btls - dd);
        for (int b = 0; b < 128 && bo + 0x14 <= de; ++b, bo += 0x14) {
            const uint32_t bName = ReadBE32(rom.data() + bo);
            const int32_t fsize = ReadBE32S(rom.data() + bo + 4);
            const uint32_t fptr = ReadBE32(rom.data() + bo + 8);
            if (bName == 0 && fsize == 0) break;
            if (fsize <= 0 || fsize > 16 || fptr < dd || fptr >= dd + (de - ds)) continue;
            const size_t fo = ds + (fptr - dd);
            for (int r = 0; r < fsize; ++r) {
                const size_t ro = fo + static_cast<size_t>(r) * 0x1C;
                if (ro + 0x1C > de) break;
                const uint32_t aptr = ReadBE32(rom.data() + ro);
                if (aptr < dd || aptr >= dd + (de - ds)) continue;
                const size_t ao = ds + (aptr - dd);
                if (ao + 0x28 > de) continue;
                const uint8_t* a = rom.data() + ao;
                const int type = a[5];
                const int lvl = a[6];
                const int hp = a[7];
                const uint32_t partsPtr = ReadBE32(a + 12);
                const uint32_t initPtr = ReadBE32(a + 16);
                const int coins = a[0x1F];
                if (hp <= 0 || lvl > 99 || coins > 99) continue;
                if (partsPtr < 0x80000000U || partsPtr >= 0x80800000U) continue;
                if (initPtr < 0x80000000U || initPtr >= 0x80800000U) continue;
                if (out.find(type) == out.end()) {
                    ActorStats st;
                    st.maxHP = hp;
                    st.level = lvl;
                    st.coinReward = coins;
                    st.escapeChance = std::min<int>(a[0x18], 100);
                    st.airLiftChance = std::min<int>(a[0x19], 100);
                    st.hurricaneChance = std::min<int>(a[0x1A], 100);
                    st.spookChance = std::min<int>(a[0x1B], 100);
                    st.upAndAwayChance = std::min<int>(a[0x1C], 100);
                    st.spinSmashReq = (a[0x1D] == 255) ? 5 : std::min<int>(a[0x1D], 5);
                    st.powerBounceChance = std::min<int>(a[0x1E], 100);
                    out[type] = st;
                }
            }
        }
    }
    return out;
}

static ordered_json DiffActorBlueprints(const std::vector<uint8_t>& v, const std::vector<uint8_t>& p, int* outCount) {
    const auto va = ParseActorsFromRom(v, 0x070E30U, 47);
    const auto pa = ParseActorsFromRom(p, FindBattleAreasOffset(p), 64);
    ordered_json actors = ordered_json::array();
    for (const auto& [type, ps] : pa) {
        ordered_json e = ordered_json::object();
        e["type"] = type;
        auto it = va.find(type);
        const bool isNew = (it == va.end());
        auto addIf = [&](const char* k, int pv, int vv) {
            if (isNew || pv != vv) e[k] = pv;
        };
        const ActorStats vs = isNew ? ActorStats{} : it->second;
        addIf("maxHP", ps.maxHP, vs.maxHP);
        addIf("level", ps.level, vs.level);
        addIf("coinReward", ps.coinReward, vs.coinReward);
        addIf("escapeChance", ps.escapeChance, vs.escapeChance);
        addIf("powerBounceChance", ps.powerBounceChance, vs.powerBounceChance);
        addIf("airLiftChance", ps.airLiftChance, vs.airLiftChance);
        addIf("hurricaneChance", ps.hurricaneChance, vs.hurricaneChance);
        addIf("spookChance", ps.spookChance, vs.spookChance);
        addIf("upAndAwayChance", ps.upAndAwayChance, vs.upAndAwayChance);
        addIf("spinSmashReq", ps.spinSmashReq, vs.spinSmashReq);
        if (e.size() > 1) actors.push_back(std::move(e));
    }
    *outCount = static_cast<int>(actors.size());
    return ordered_json{ { "format", "paperboat-actor-blueprints" }, { "version", 1 }, { "actors", std::move(actors) } };
}

// ============================================================================
// Messages (incl. Star Rod section 0x2F)
// ============================================================================
static std::map<uint32_t, std::vector<uint8_t>> ParseMessages(const std::vector<uint8_t>& rom) {
    constexpr size_t kBase = 0x01B83000U;
    std::map<uint32_t, std::vector<uint8_t>> msgs;
    if (kBase + 8 > rom.size()) return msgs;

    std::vector<uint32_t> secOffs;
    uint32_t limit = 0x400;
    for (uint32_t i = 0; i * 4 < limit && kBase + (i + 1) * 4 <= rom.size(); ++i) {
        const uint32_t so = ReadBE32(rom.data() + kBase + i * 4);
        if (so == 0 || kBase + so >= rom.size()) break;
        secOffs.push_back(so);
        if (so < limit) limit = so;
    }

    for (size_t s = 0; s < secOffs.size(); ++s) {
        const uint32_t so = secOffs[s];
        const size_t nextSo = (s + 1 < secOffs.size()) ? secOffs[s + 1] : (rom.size() - kBase);
        uint32_t firstMo = 0;
        for (uint32_t idx = 0;; ++idx) {
            const size_t pos = kBase + so + idx * 4;
            if (pos >= kBase + nextSo || pos + 4 > rom.size()) break;
            const uint32_t mo = ReadBE32(rom.data() + pos);
            if (mo == 0 || kBase + mo >= rom.size()) break;
            if (idx == 0) firstMo = mo;
            if (firstMo > so && so + idx * 4 >= firstMo) break;
            const size_t absOff = kBase + mo;
            const size_t maxScan = std::min<size_t>(rom.size(), absOff + 0x1000);
            const uint8_t* endPtr = static_cast<const uint8_t*>(
                std::memchr(rom.data() + absOff, 0xFD, maxScan - absOff)
            );
            if (endPtr != nullptr) {
                const size_t len = static_cast<size_t>(endPtr - (rom.data() + absOff)) + 1;
                msgs[(static_cast<uint32_t>(s) << 16) | idx].assign(rom.data() + absOff, rom.data() + absOff + len);
            }
        }
    }
    return msgs;
}

// ============================================================================
// MapFS: Title Screen, Collisions (*_hit), Backgrounds (*_bg)
// ============================================================================
struct MapFsItem {
    size_t romOff = 0;
    size_t compLen = 0;
};

static std::unordered_map<std::string, MapFsItem> ParseMapFs(const std::vector<uint8_t>& rom) {
    constexpr size_t kFirst = 0x01E40000U + 0x20U;
    std::unordered_map<std::string, MapFsItem> out;
    for (size_t pos = kFirst; pos + 0x1C <= rom.size(); pos += 0x1C) {
        char nameBuf[17] = {};
        std::memcpy(nameBuf, rom.data() + pos, 16);
        std::string name(nameBuf);
        if (name.empty() || name == "end_data") break;
        const uint32_t rel = ReadBE32(rom.data() + pos + 16);
        const uint32_t clen = ReadBE32(rom.data() + pos + 20);
        if (kFirst + rel + clen <= rom.size()) {
            out[name] = { kFirst + rel, clen };
        }
    }
    return out;
}

static void ByteSwapHitHeader(std::vector<uint8_t>& buf, uint32_t off) {
    const size_t sz = buf.size();
    if (off == 0 || off + 0x18 > sz) return;
    const uint16_t numColl = ReadBE16(buf.data() + off);
    const uint32_t collOff = ReadBE32(buf.data() + off + 4);
    const uint16_t numVerts = ReadBE16(buf.data() + off + 8);
    const uint32_t vertOff = ReadBE32(buf.data() + off + 12);
    const uint16_t bbSize = ReadBE16(buf.data() + off + 16);
    const uint32_t bbOff = ReadBE32(buf.data() + off + 20);

    BSwap16Range(buf.data(), sz, off, 1);
    BSwap32Range(buf.data(), sz, off + 4, 1);
    BSwap16Range(buf.data(), sz, off + 8, 1);
    BSwap32Range(buf.data(), sz, off + 12, 1);
    BSwap16Range(buf.data(), sz, off + 16, 1);
    BSwap32Range(buf.data(), sz, off + 20, 1);

    if (collOff > 0 && collOff + static_cast<size_t>(numColl) * 0x0C <= sz) {
        for (uint16_t i = 0; i < numColl; ++i) {
            const size_t c = collOff + static_cast<size_t>(i) * 0x0C;
            const uint16_t numTris = ReadBE16(buf.data() + c + 6);
            const uint32_t trisOff = ReadBE32(buf.data() + c + 8);
            BSwap16Range(buf.data(), sz, c, 4);
            BSwap32Range(buf.data(), sz, c + 8, 1);
            if (numTris > 0 && trisOff > 0 && trisOff + static_cast<size_t>(numTris) * 4 <= sz) {
                BSwap32Range(buf.data(), sz, trisOff, numTris);
            }
        }
    }
    if (vertOff > 0 && vertOff + static_cast<size_t>(numVerts) * 6 <= sz) {
        BSwap16Range(buf.data(), sz, vertOff, static_cast<size_t>(numVerts) * 3);
    }
    if (bbOff > 0 && bbSize > 0 && bbOff + static_cast<size_t>(bbSize) * 4 <= sz) {
        BSwap32Range(buf.data(), sz, bbOff, bbSize);
    }
}

static void ByteSwapCollision(std::vector<uint8_t>& buf) {
    if (buf.size() < 8) return;
    const uint32_t collOff = ReadBE32(buf.data());
    const uint32_t zoneOff = ReadBE32(buf.data() + 4);
    BSwap32Range(buf.data(), buf.size(), 0, 2);
    ByteSwapHitHeader(buf, collOff);
    ByteSwapHitHeader(buf, zoneOff);
}

static void ByteSwapSprite(std::vector<uint8_t>& buf) {
    const size_t sz = buf.size();
    if (sz < 16) return;
    const uint32_t rastersOff = ReadBE32(buf.data());
    const uint32_t palettesOff = ReadBE32(buf.data() + 4);
    BSwap32Range(buf.data(), sz, 0, 4);

    std::vector<uint32_t> animOffs;
    for (size_t pos = 0x10; pos + 4 <= sz; pos += 4) {
        const uint32_t val = ReadBE32(buf.data() + pos);
        BSwap32Range(buf.data(), sz, pos, 1);
        if (val == 0xFFFFFFFFU) break;
        animOffs.push_back(val);
    }
    if (rastersOff > 0 && rastersOff < sz) {
        for (size_t pos = rastersOff; pos + 4 <= sz; pos += 4) {
            const uint32_t val = ReadBE32(buf.data() + pos);
            BSwap32Range(buf.data(), sz, pos, 1);
            if (val == 0xFFFFFFFFU) break;
            if (val > 0 && val + 4 <= sz) BSwap32Range(buf.data(), sz, val, 1);
        }
    }
    if (palettesOff > 0 && palettesOff < sz) {
        for (size_t pos = palettesOff; pos + 4 <= sz; pos += 4) {
            const uint32_t val = ReadBE32(buf.data() + pos);
            BSwap32Range(buf.data(), sz, pos, 1);
            if (val == 0xFFFFFFFFU) break;
        }
    }
    std::unordered_set<uint32_t> seenAnims, seenComps, seenCmds;
    for (uint32_t ao : animOffs) {
        if (ao == 0 || ao >= sz || !seenAnims.insert(ao).second) continue;
        for (size_t pos = ao; pos + 4 <= sz; pos += 4) {
            const uint32_t co = ReadBE32(buf.data() + pos);
            BSwap32Range(buf.data(), sz, pos, 1);
            if (co == 0xFFFFFFFFU) break;
            if (co == 0 || co + 12 > sz || !seenComps.insert(co).second) continue;
            const uint32_t cmdOff = ReadBE32(buf.data() + co);
            const int16_t cmdSize = ReadBE16S(buf.data() + co + 4);
            BSwap32Range(buf.data(), sz, co, 1);
            BSwap16Range(buf.data(), sz, co + 4, 4);
            if (cmdOff > 0 && cmdOff < sz && cmdSize > 0 && seenCmds.insert(cmdOff).second) {
                const size_t n = std::min<size_t>(static_cast<size_t>(cmdSize) / 2, (sz - cmdOff) / 2);
                BSwap16Range(buf.data(), sz, cmdOff, n);
            }
        }
    }
}

static bool AddZipBytes(zip_t* zf, const std::string& name, const std::vector<uint8_t>& data) {
    uint8_t* copy = static_cast<uint8_t*>(std::malloc(data.size() > 0 ? data.size() : 1));
    if (copy == nullptr) return false;
    if (!data.empty()) std::memcpy(copy, data.data(), data.size());
    zip_source_t* src = zip_source_buffer(zf, copy, data.size(), 1);
    if (src == nullptr) {
        std::free(copy);
        return false;
    }
    if (zip_file_add(zf, name.c_str(), src, ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8) < 0) {
        zip_source_free(src);
        return false;
    }
    return true;
}

static bool AddZipString(zip_t* zf, const std::string& name, const std::string& text) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    return AddZipBytes(zf, name, bytes);
}

} // namespace

ConvertResult ConvertModFile(
    const std::filesystem::path& vanillaRomPath,
    const std::filesystem::path& modPath,
    const std::filesystem::path& outO2rPath,
    const std::string& displayNameOverride
) {
    ConvertResult res;
    std::vector<uint8_t> vanillaRom, modRaw, patchedRom;
    if (!ReadFileBytes(vanillaRomPath, &vanillaRom, &res.error)) return res;
    if (!NormalizeN64Rom(vanillaRom, &res.error)) return res;
    if (!ReadFileBytes(modPath, &modRaw, &res.error)) return res;
    if (!ApplyPmsrMod(vanillaRom, modRaw, &patchedRom, &res.error)) return res;

    std::string stem = modPath.stem().string();
    std::string displayName = displayNameOverride.empty() ? stem : displayNameOverride;
    std::replace(displayName.begin(), displayName.end(), '_', ' ');
    std::string campaignId = ModManager::SanitizeNamespace(stem);
    if (campaignId.empty()) campaignId = "star_rod_mod";

    res.campaignId = campaignId;
    res.campaignName = displayName;

    std::error_code ec;
    std::filesystem::create_directories(outO2rPath.parent_path(), ec);
    const std::filesystem::path tmpPath = outO2rPath.string() + ".tmp";
    std::filesystem::remove(tmpPath, ec);

    int zipErr = 0;
    zip_t* zf = zip_open(tmpPath.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zipErr);
    if (zf == nullptr) {
        res.error = "Failed to create output .o2r archive.";
        return res;
    }

    // 1. Tables
    const auto itemsJson = DiffItemTable(vanillaRom, patchedRom, &res.itemOverrides);
    const auto movesJson = DiffMoveTable(vanillaRom, patchedRom, &res.moveOverrides);
    const auto actorsJson = DiffActorBlueprints(vanillaRom, patchedRom, &res.actorOverrides);

    if (res.itemOverrides > 0) AddZipString(zf, "tables/items.json", itemsJson.dump(2) + "\n");
    if (res.moveOverrides > 0) AddZipString(zf, "tables/moves.json", movesJson.dump(2) + "\n");
    if (res.actorOverrides > 0) AddZipString(zf, "tables/actor_blueprints.json", actorsJson.dump(2) + "\n");

    // 2. Messages (incl. Section 0x2F)
    const auto vMsgs = ParseMessages(vanillaRom);
    const auto pMsgs = ParseMessages(patchedRom);
    for (const auto& [msgId, data] : pMsgs) {
        auto it = vMsgs.find(msgId);
        if (it == vMsgs.end()) {
            ++res.messagesAdded;
        } else if (it->second != data) {
            ++res.messagesModified;
        } else {
            continue;
        }
        char pathBuf[48];
        std::snprintf(pathBuf, sizeof(pathBuf), "messages/mod_%02X_%04X", msgId >> 16, msgId & 0xFFFFU);
        AddZipBytes(zf, pathBuf, PackO2rBlob(data.data(), data.size()));
    }

    // 3. MapFS: Title Screen, Collisions, Backgrounds
    const auto vMapFs = ParseMapFs(vanillaRom);
    const auto pMapFs = ParseMapFs(patchedRom);
    for (const auto& [name, item] : pMapFs) {
        auto vit = vMapFs.find(name);
        if (vit != vMapFs.end() && vit->second.compLen == item.compLen &&
            std::memcmp(vanillaRom.data() + vit->second.romOff, patchedRom.data() + item.romOff, item.compLen) == 0) {
            continue;
        }
        std::vector<uint8_t> raw;
        const uint8_t* src = patchedRom.data() + item.romOff;
        if (item.compLen >= 4 && std::memcmp(src, "Yay0", 4) == 0) {
            if (!DecompressYay0(src, item.compLen, &raw)) continue;
        } else {
            raw.assign(src, src + item.compLen);
        }

        if (name == "title_data") {
            struct TitleSlice { const char* id; size_t off; size_t sz; uint32_t fmt; uint32_t w; uint32_t h; };
            static const TitleSlice kSlices[] = {
                { "title_logo", 0x2210, 89600, 1, 200, 112 },
                { "title_copyright", 0x0010, 4608, 8, 144, 32 },
                { "title_press_start", 0x1210, 4096, 8, 128, 32 },
            };
            for (const auto& s : kSlices) {
                if (s.off + s.sz <= raw.size()) {
                    AddZipBytes(zf, std::string("title_screen/") + s.id, PackO2rBlob(raw.data() + s.off, s.sz));
                    AddZipBytes(zf, std::string("title_screen/") + s.id + "_img",
                                PackO2rTexture(s.fmt, s.w, s.h, raw.data() + s.off, s.sz));
                    res.titleAssets += 2;
                }
            }
        } else if (name.size() > 4 && name.compare(name.size() - 4, 4, "_hit") == 0) {
            ByteSwapCollision(raw);
            AddZipBytes(zf, "collisions/" + name, PackO2rBlob(raw.data(), raw.size()));
            ++res.collisions;
        } else if (name.size() > 3 && name.compare(name.size() - 3, 3, "_bg") == 0 && raw.size() >= 0x10) {
            const uint32_t rOff = ReadBE32(raw.data()) - 0x80200000U;
            const uint32_t p0Off = ReadBE32(raw.data() + 4) - 0x80200000U;
            const uint16_t w = ReadBE16(raw.data() + 12);
            const uint16_t h = ReadBE16(raw.data() + 14);
            const size_t rSz = static_cast<size_t>(w) * h;
            if (rOff + rSz <= raw.size() && p0Off + 512 <= raw.size()) {
                AddZipBytes(zf, "backgrounds/" + name, PackO2rTexture(4, w, h, raw.data() + rOff, rSz));
                AddZipBytes(zf, "backgrounds/" + name + "_pal0", PackO2rTexture(2, 256, 1, raw.data() + p0Off, 512));
                res.backgrounds += 2;
            }
        }
    }

    // 4. NPC & Enemy Sprites
    constexpr size_t kSprBase = 0x01943010U;
    if (kSprBase + 16 <= patchedRom.size() && kSprBase + 16 <= vanillaRom.size()) {
        auto parseIdx = [](const std::vector<uint8_t>& rom, size_t* idxBaseOut) -> std::vector<uint32_t> {
            const uint32_t rel = ReadBE32(rom.data() + kSprBase + 8);
            const size_t idxBase = kSprBase + rel;
            *idxBaseOut = idxBase;
            if (idxBase + 8 > rom.size()) return {};
            const uint32_t count = ReadBE32(rom.data() + idxBase) / 4;
            if (count <= 1 || idxBase + count * 4 > rom.size()) return {};
            std::vector<uint32_t> offs(count);
            for (uint32_t i = 0; i < count; ++i) offs[i] = ReadBE32(rom.data() + idxBase + i * 4);
            return offs;
        };
        size_t vIdxBase = 0, pIdxBase = 0;
        const auto vOffs = parseIdx(vanillaRom, &vIdxBase);
        const auto pOffs = parseIdx(patchedRom, &pIdxBase);
        for (size_t i = 0; i + 1 < pOffs.size(); ++i) {
            const size_t ps = pIdxBase + pOffs[i], pe = pIdxBase + pOffs[i + 1];
            if (ps >= pe || pe > patchedRom.size()) continue;
            bool changed = true;
            bool isNew = true;
            if (i + 1 < vOffs.size()) {
                isNew = false;
                const size_t vs = vIdxBase + vOffs[i], ve = vIdxBase + vOffs[i + 1];
                if (ve - vs == pe - ps && ve <= vanillaRom.size() &&
                    std::memcmp(vanillaRom.data() + vs, patchedRom.data() + ps, pe - ps) == 0) {
                    changed = false;
                }
            }
            if (!changed) continue;
            std::vector<uint8_t> dec;
            const uint8_t* src = patchedRom.data() + ps;
            if (pe - ps >= 4 && std::memcmp(src, "Yay0", 4) == 0) {
                if (!DecompressYay0(src, pe - ps, &dec)) continue;
            } else {
                dec.assign(src, src + (pe - ps));
            }
            ByteSwapSprite(dec);
            char sprPath[48];
            std::snprintf(sprPath, sizeof(sprPath), "sprites/npc_sprite_%03zu", i);
            AddZipBytes(zf, sprPath, PackO2rBlob(dec.data(), dec.size()));
            if (isNew) ++res.spritesAdded;
            else ++res.spritesModified;
        }
    }

    // 5. mod.json manifest
    ordered_json features = ordered_json::array();
    if (res.itemOverrides > 0 || res.moveOverrides > 0 || res.actorOverrides > 0) {
        features.push_back("tables");
    }
    ordered_json manifest = {
        { "format", "paperboat-mod" },
        { "schemaVersion", 1 },
        { "id", campaignId },
        { "name", displayName },
        { "version", "1.0" },
        { "author", "Star Rod Mod (Converted on-device)" },
        { "type", "campaign" },
        { "baseRom", "us" },
        { "saveNamespace", campaignId },
        { "requires", { { "minPlatformApi", 1 }, { "features", features } } },
        { "tables",
          {
              { "actorBlueprints", res.actorOverrides > 0 ? json("tables/actor_blueprints.json") : json(nullptr) },
              { "items", res.itemOverrides > 0 ? json("tables/items.json") : json(nullptr) },
              { "moves", res.moveOverrides > 0 ? json("tables/moves.json") : json(nullptr) },
          } },
        { "scripts", { { "entry", nullptr } } },
    };
    AddZipString(zf, "mod.json", manifest.dump(2) + "\n");

    if (zip_close(zf) != 0) {
        std::filesystem::remove(tmpPath, ec);
        res.error = "Failed to finalize output .o2r archive.";
        return res;
    }

    std::filesystem::remove(outO2rPath, ec);
    std::filesystem::rename(tmpPath, outO2rPath, ec);
    if (ec) {
        res.error = "Failed to move output .o2r into mods/: " + ec.message();
        return res;
    }

    SPDLOG_INFO("StarRodConverter: converted '{}' -> '{}' ({} items, {} moves, {} actors, {} msgs, {} colls, {} sprs)",
                modPath.filename().string(), outO2rPath.filename().string(), res.itemOverrides, res.moveOverrides,
                res.actorOverrides, res.messagesAdded + res.messagesModified, res.collisions,
                res.spritesAdded + res.spritesModified);
    res.ok = true;
    return res;
}

} // namespace StarRodConverter
