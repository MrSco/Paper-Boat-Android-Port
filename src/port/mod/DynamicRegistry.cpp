#include "DynamicRegistry.h"
#include "ModManager.h"
#include "RuntimeEvt.h"
#include "port/enhancements/gameplay/ActorBlueprints.h"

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

struct RegisteredStage {
    std::string id;
    std::string texture;
    std::string shape;
    std::string hit;
    std::string bg;
    std::vector<s32> foregroundModels;
    Stage stage = {};
    StageListRow row = {};
};

struct RegisteredBattle {
    s32 battleID = 0;
    std::string name;
    std::vector<FormationRow> formation;
    std::vector<Vec3i> customHomes;
    Battle battle = {};
    StageListRow* defaultStage = nullptr;
};

static inline uint32_t PackMapKey(s16 areaID, s16 mapID) {
    return (static_cast<uint32_t>(static_cast<uint16_t>(areaID)) << 16) |
           static_cast<uint32_t>(static_cast<uint16_t>(mapID));
}

std::vector<std::unique_ptr<RegisteredMap>> sMaps;
std::unordered_map<uint32_t, RegisteredMap*> sMapsByIds;
std::unordered_map<std::string, RegisteredMap*> sMapsByName;

std::vector<std::unique_ptr<RegisteredStage>> sStages;
std::unordered_map<std::string, RegisteredStage*> sStagesById;
std::vector<std::unique_ptr<RegisteredBattle>> sBattles;
std::unordered_map<s32, RegisteredBattle*> sBattlesById;

static ActorBlueprint* FindBlueprintByActorType(s32 actorType) {
    const auto catalog = ActorBlueprints::GetCatalog();
    for (const auto& entry : catalog) {
        if (entry.actorType == actorType && entry.blueprint != nullptr) {
            return const_cast<ActorBlueprint*>(entry.blueprint);
        }
    }
    return nullptr;
}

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
    (void) stageID;
    auto it = sBattlesById.find(battleID);
    if (it == sBattlesById.end()) {
        return 0;
    }
    if (outBattle != nullptr) {
        *outBattle = &it->second->battle;
    }
    if (outStage != nullptr) {
        *outStage = it->second->defaultStage;
    }
    return 1;
}

} // extern "C"

namespace DynamicRegistry {

void Clear() {
    sMapsByIds.clear();
    sMapsByName.clear();
    sMaps.clear();
    sBattlesById.clear();
    sBattles.clear();
    sStagesById.clear();
    sStages.clear();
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
    try {
        for (const auto& entry : root["maps"]) {
            if (!entry.is_object()) {
                continue;
            }
            const std::string mapName = entry.value("id", "");
            if (mapName.empty() || mapName.size() > 15) {
                SPDLOG_WARN("DynamicRegistry: skipping invalid map id '{}' (must be 1..15 chars)", mapName);
                continue;
            }

            const std::string mainScriptName = entry.value("mainScript", "");
            EvtScript* mainScript = mainScriptName.empty() ? nullptr : RuntimeEvt::GetScript(mainScriptName);
            if (!mainScriptName.empty() && mainScript == nullptr) {
                SPDLOG_WARN("DynamicRegistry: skipping map '{}' because mainScript '{}' was not found", mapName,
                            mainScriptName);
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

            reg->settings.entryList =
                reg->entryList.empty() ? nullptr : reinterpret_cast<EntryList*>(reg->entryList.data());
            reg->settings.entryCount = static_cast<s32>(reg->entryList.size());
            reg->settings.tattle.msgID = entry.value("tattleMsg", 0);
            reg->settings.main = mainScript;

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
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Malformed maps registry entry: ") + ex.what();
        }
        return false;
    }

    SPDLOG_INFO("DynamicRegistry: registered {} campaign maps", added);
    return true;
}

bool LoadBattlesJson(const std::string& jsonText, std::string* error) {
    json root;
    try {
        root = json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Invalid battles registry JSON: ") + ex.what();
        }
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "paperboat-battle-registry") {
        if (error) {
            *error = "Invalid battle registry format (expected 'paperboat-battle-registry')";
        }
        return false;
    }

    if (root.contains("stages") && root["stages"].is_object()) {
        for (const auto& [stageId, s] : root["stages"].items()) {
            if (!s.is_object()) {
                continue;
            }
            auto reg = std::make_unique<RegisteredStage>();
            reg->id = stageId;
            reg->texture = s.value("texture", "");
            reg->shape = s.value("shape", "");
            reg->hit = s.value("hit", "");
            reg->bg = s.value("bg", "");

            reg->stage.texture = reg->texture.empty() ? nullptr : reg->texture.data();
            reg->stage.shape = reg->shape.empty() ? nullptr : reg->shape.c_str();
            reg->stage.hit = reg->hit.empty() ? nullptr : reg->hit.c_str();
            reg->stage.bg = reg->bg.empty() ? nullptr : reg->bg.data();

            const std::string preScript = s.value("preBattleScript", "");
            const std::string postScript = s.value("postBattleScript", "");
            if (!preScript.empty()) {
                reg->stage.preBattle = RuntimeEvt::GetScript(preScript);
            }
            if (!postScript.empty()) {
                reg->stage.postBattle = RuntimeEvt::GetScript(postScript);
            }

            reg->row.name = reg->id.c_str();
            reg->row.stage = &reg->stage;

            RegisteredStage* raw = reg.get();
            sStages.push_back(std::move(reg));
            sStagesById[stageId] = raw;
        }
    }

    size_t added = 0;
    if (root.contains("battles") && root["battles"].is_array()) {
        for (const auto& b : root["battles"]) {
            if (!b.is_object() || !b.contains("battleID")) {
                continue;
            }
            auto reg = std::make_unique<RegisteredBattle>();
            reg->battleID = b["battleID"].get<s32>();
            reg->name = b.value("name", "ModBattle");

            if (b.contains("formation") && b["formation"].is_array()) {
                // Pre-size customHomes so vector pointers stay stable.
                reg->customHomes.reserve(b["formation"].size());
                for (const auto& f : b["formation"]) {
                    if (!f.is_object()) {
                        continue;
                    }
                    ActorBlueprint* bp = FindBlueprintByActorType(f.value("actorType", 0));
                    if (bp == nullptr) {
                        SPDLOG_WARN("DynamicRegistry: unknown actorType {} in battle {:#x}", f.value("actorType", 0),
                                    reg->battleID);
                        continue;
                    }
                    FormationRow row = {};
                    row.actor = bp;
                    if (f.contains("homePos") && f["homePos"].is_array() && f["homePos"].size() >= 3) {
                        Vec3i pos = { f["homePos"][0].get<s32>(), f["homePos"][1].get<s32>(),
                                      f["homePos"][2].get<s32>() };
                        reg->customHomes.push_back(pos);
                        row.home.vec = &reg->customHomes.back();
                    } else {
                        row.home.index = f.value("homeIndex", 0);
                    }
                    row.priority = f.value("priority", 10);
                    row.var0 = f.value("var0", 0);
                    row.var1 = f.value("var1", 0);
                    row.var2 = f.value("var2", 0);
                    row.var3 = f.value("var3", 0);
                    reg->formation.push_back(row);
                }
            }

            reg->battle.name = reg->name.c_str();
            reg->battle.formationSize = static_cast<s32>(reg->formation.size());
            reg->battle.formation =
                reg->formation.empty() ? nullptr : reinterpret_cast<Formation*>(reg->formation.data());

            const std::string stageId = b.value("stageId", "");
            auto sit = sStagesById.find(stageId);
            if (sit != sStagesById.end()) {
                reg->battle.stage = &sit->second->stage;
                reg->defaultStage = &sit->second->row;
            }

            const std::string startScript = b.value("onBattleStartScript", "");
            if (!startScript.empty()) {
                reg->battle.onBattleStart = RuntimeEvt::GetScript(startScript);
            }

            RegisteredBattle* raw = reg.get();
            sBattles.push_back(std::move(reg));
            sBattlesById[raw->battleID] = raw;
            ++added;
        }
    }

    SPDLOG_INFO("DynamicRegistry: registered {} campaign battles ({} stages)", added, sStages.size());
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

    // Load optional Phase 2 EVT bundle before map/battle registries so script pointers resolve.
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

    if (ModManager::ReadActiveCampaignFile("battles/registry.json", &text)) {
        if (!LoadBattlesJson(text, &error)) {
            SPDLOG_WARN("DynamicRegistry: failed to load battles/registry.json: {}", error);
        }
    }
}

size_t CountRegisteredMaps() {
    return sMaps.size();
}

size_t CountRegisteredBattles() {
    return sBattles.size();
}

} // namespace DynamicRegistry
