#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common.h"

namespace RuntimeEvt {

typedef ApiStatus (*ApiFuncPtr)(struct Evt* script, bool isInitialCall);

// Registers built-in core Paper Mario API_CALLABLE symbols.
void Init();

// Registers (or overrides) a named API_CALLABLE symbol. Also used in Phase 3
// by the Lua scripting runtime to expose Lua-backed API_CALLABLEs to EVT scripts.
void RegisterApiSymbol(const std::string& name, ApiFuncPtr fn);
ApiFuncPtr LookupApiSymbol(const std::string& name);
size_t CountRegisteredSymbols();

// Loads a portable .pbevt.json bundle (scripts + data buffers + relocations),
// widens 32-bit EVT words to 64-bit native Bytecode, and resolves all relocs.
bool LoadBundleJson(const std::string& jsonText, std::string* error);

// Clears all runtime-loaded EVT scripts and data buffers (e.g. on campaign reset).
void ClearLoadedBundles();

// Returns a persistent EvtScript* (Bytecode*) for a loaded script name, or nullptr.
EvtScript* GetScript(const std::string& name);
size_t CountLoadedScripts();

} // namespace RuntimeEvt
