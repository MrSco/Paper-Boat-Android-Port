#include "DynamicRegistry.h"
#include "ModManager.h"
#include "RuntimeEvt.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "common.h"
#include "battle/battle.h"

using nlohmann::json;

namespace {

struct RegisteredMap {
    s16 areaID = 0;
    s16 mapID = 0;
    std::string id;
    std::string bgName;
    std::vector<Vec4f> entryList;
    MapSettings settings = {};
    MapConfig config = {};
};

static inline uint32_t PackMapKey(s16 areaID, s16 mapID) {
    return (static_cast<uint32_t>(static_cast<uint16_t>(areaID)) << 16) |
           static_cast<uint32_t>(static_cast<uint16_t>(mapID));
}

std::vector<std::unique_ptr<RegisteredMap>> sMaps;
std::unordered_map<uint32_t, RegisteredMap*> sMapsByIds;
std::unordered_map<std::string, RegisteredMap*> sMapsByName;

} // namespace

extern "C" {

MapConfig* ModRegistry_ResolveMapConfig(int16_t areaID, int16_t mapID) {
    auto it = sMapsByIds.find(PackMapKey(areaID, mapID));
    if (it == sMapsByIds.end()) {
        return nullptr;
    }
    return &it->second->config;
}

int32_t ModRegistry_FindMapByName(const char* mapName, int16_t* areaID, int16_t* mapID) {
    if (mapName == nullptr) {
        return 0;
    }
    auto it = sMapsByName.find(mapName);
    if (it == sMapsByName.end()) {
        return 0;
    }
    if (areaID != nullptr) {
        *areaID = it->second->areaID;
    }
    if (mapID != nullptr) {
        *mapID = it->second->mapID;
    }
    return 1;
}

int32_t ModRegistry_ResolveBattle(int32_t battleID, int32_t stageID, Battle** outBattle, StageListRow** outStage) {
    (void) battleID;
    (void) stageID;
    (void) outBattle;
    (void) outStage;
    // Dynamic battle formations/stages registry hook (populated when battles/registry.json is loaded).
    return 0;
}

} // extern "C"

namespace DynamicRegistry {

void Clear() {
    sMapsByIds.clear();
    sMapsByName.clear();
    sMaps.clear();
}

bool LoadMapsJson(const std::string& jsonText, std::string* error) {
    json root;
    try {
        root = json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Invalid maps registry JSON: ") + ex.what();
        }
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "paperboat-map-registry" ||
        !root.contains("maps") || !root["maps"].is_array()) {
        if (error) {
            *error = "Invalid map registry format (expected 'paperboat-map-registry' with 'maps' array)";
        }
        return false;
    }

    size_t added = 0;
    for (const auto& entry : root["maps"]) {
        if (!entry.is_object()) {
            continue;
        }
        const std::string mapName = entry.value("id", "");
        if (mapName.empty()) {
            continue;
        }

        auto reg = std::make_unique<RegisteredMap>();
        reg->areaID = static_cast<s16>(entry.value("areaID", 0));
        reg->mapID = static_cast<s16>(entry.value("mapID", 0));
        reg->id = mapName;
        reg->bgName = entry.value("bgName", "");

        if (entry.contains("entries") && entry["entries"].is_array()) {
            for (const auto& e : entry["entries"]) {
                if (e.is_array() && e.size() >= 4) {
                    Vec4f v;
                    v.x = e[0].get<f32>();
                    v.y = e[1].get<f32>();
                    v.z = e[2].get<f32>();
                    v.yaw = e[3].get<f32>();
                    reg->entryList.push_back(v);
                }
            }
        }

        reg->settings.entryList = reg->entryList.empty() ? nullptr : reinterpret_cast<EntryList*>(reg->entryList.data());
        reg->settings.entryCount = static_cast<s32>(reg->entryList.size());
        reg->settings.tattle.msgID = entry.value("tattleMsg", 0);

        const std::string mainScriptName = entry.value("mainScript", "");
        if (!mainScriptName.empty()) {
            reg->settings.main = RuntimeEvt::GetScript(mainScriptName);
        }

        reg->config.id = reg->id.data();
        reg->config.settings = &reg->settings;
        reg->config.dmaStart = nullptr;
        reg->config.dmaEnd = nullptr;
        reg->config.dmaDest = nullptr;
        reg->config.bgName = reg->bgName.empty() ? nullptr : reg->bgName.data();
        reg->config.init = nullptr;
        reg->config.songVariation = static_cast<s32>(entry.value("songVariation", 0));

        RegisteredMap* raw = reg.get();
        sMaps.push_back(std::move(reg));
        sMapsByIds[PackMapKey(raw->areaID, raw->mapID)] = raw;
        sMapsByName[raw->id] = raw;
        ++added;
    }

    SPDLOG_INFO("DynamicRegistry: registered {} campaign maps", added);
    return true;
}

void LoadFromActiveCampaign() {
    Clear();
    RuntimeEvt::ClearLoadedBundles();
    RuntimeEvt::Init();

    const ModManager::ModManifest* campaign = ModManager::GetActiveCampaign();
    if (campaign == nullptr) {
        return;
    }

    std::string text;
    std::string error;

    // Load optional Phase 2 EVT bundle before map registry so MapSettings::main resolves.
    if (ModManager::ReadActiveCampaignFile("evt/bundle.pbevt.json", &text)) {
        if (!RuntimeEvt::LoadBundleJson(text, &error)) {
            SPDLOG_WARN("DynamicRegistry: failed to load evt/bundle.pbevt.json: {}", error);
        }
    }

    if (ModManager::ReadActiveCampaignFile("maps/registry.json", &text)) {
        if (!LoadMapsJson(text, &error)) {
            SPDLOG_WARN("DynamicRegistry: failed to load maps/registry.json: {}", error);
        }
    }
}

size_t CountRegisteredMaps() {
    return sMaps.size();
}

} // namespace DynamicRegistry
