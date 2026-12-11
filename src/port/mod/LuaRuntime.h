#pragma once

#include <cstddef>
#include <string>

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

} // namespace LuaRuntime
