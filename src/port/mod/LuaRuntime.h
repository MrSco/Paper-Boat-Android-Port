#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace LuaRuntime {

// Registers GameEvent listeners (must be called AFTER PortEnhancements_Init()).
void RegisterEventHooks();

// Shuts down and destroys the active campaign's Lua VM (if any).
void Shutdown();

// Loads and executes `scripts.entry` from the active campaign's .o2r archive.
// Must run before DynamicRegistry::LoadFromActiveCampaign() so any Lua-registered
// API_CALLABLEs are available when .pbevt.json bundles relocate.
void LoadFromActiveCampaign();

// Executes a Lua chunk directly (useful for testing or dev console).
bool ExecuteString(const std::string& code, const std::string& chunkName, std::string* error);

bool IsActive();
size_t CountRegisteredEvtApis();

// Persistent per-save-slot integer variables stored in fileN.json under "modVars".
void SetSaveVar(const std::string& key, int32_t value);
int32_t GetSaveVar(const std::string& key, int32_t defaultValue);
void ClearSaveVars();
const std::unordered_map<std::string, int32_t>& GetAllSaveVars();

} // namespace LuaRuntime
