#pragma once

#include <stdint.h>

struct MapConfig;
struct Battle;
struct StageListRow;

#ifdef __cplusplus
extern "C" {
#endif

// C-callable lookup hooks invoked by src/world/world.c and src/battle/battle.cpp.
// Return nullptr / 0 when no mod override exists for the requested ID.
struct MapConfig* ModRegistry_ResolveMapConfig(int16_t areaID, int16_t mapID);
int32_t ModRegistry_FindMapByName(const char* mapName, int16_t* areaID, int16_t* mapID);
int32_t ModRegistry_ResolveBattle(
    int32_t battleID, int32_t stageID, struct Battle** outBattle, struct StageListRow** outStage
);

#ifdef __cplusplus
}

#include <cstddef>
#include <string>

namespace DynamicRegistry {

void Clear();
bool LoadMapsJson(const std::string& jsonText, std::string* error);
bool LoadBattlesJson(const std::string& jsonText, std::string* error);
void LoadFromActiveCampaign();

size_t CountRegisteredMaps();
size_t CountRegisteredBattles();

} // namespace DynamicRegistry
#endif
