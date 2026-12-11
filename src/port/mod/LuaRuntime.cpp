#include "LuaRuntime.h"
#include "ModManager.h"
#include "RuntimeEvt.h"

#include "port/hooks/Events.h"

#include <spdlog/spdlog.h>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common.h"
#include "battle/battle.h"

namespace LuaRuntime {

static constexpr size_t kMaxLuaEvtApis = 64;
static constexpr int kLuaInstructionLimit = 500000;

static void LuaInstructionLimitHook(lua_State* L, lua_Debug*) {
    luaL_error(L, "Lua script exceeded instruction limit (%d)", kLuaInstructionLimit);
}

static void ArmInstructionLimit(lua_State* L) {
    lua_sethook(L, LuaInstructionLimitHook, LUA_MASKCOUNT, kLuaInstructionLimit);
}

struct EvtApiSlot {
    std::string name;
    int luaFuncRef = LUA_NOREF;
};

static std::mutex sMutex;
static lua_State* sL = nullptr;
static bool sHooksRegistered = false;
static std::unordered_map<std::string, std::vector<int>> sEventCallbacks;
static std::unordered_map<std::string, int32_t> sSaveVars;
static std::array<EvtApiSlot, kMaxLuaEvtApis> sEvtSlots;
static size_t sNextEvtSlot = 0;

// Active Evt* context during a Lua API_CALLABLE invocation.
struct ActiveEvtContext {
    Evt* script = nullptr;
    bool isInitialCall = false;
};
static thread_local ActiveEvtContext sActiveEvt;

static void ClearLuaStateLocked() {
    if (sL != nullptr) {
        lua_close(sL);
        sL = nullptr;
    }
    sEventCallbacks.clear();
    for (auto& slot : sEvtSlots) {
        slot.name.clear();
        slot.luaFuncRef = LUA_NOREF;
    }
    sNextEvtSlot = 0;
}

// ============================================================================
// Lua-backed API_CALLABLE trampolines (64 compile-time slots)
// ============================================================================
static ApiStatus DispatchLuaEvtSlot(size_t slotIndex, Evt* script, bool isInitialCall) {
    std::lock_guard<std::mutex> lock(sMutex);
    if (sL == nullptr || slotIndex >= kMaxLuaEvtApis) {
        return ApiStatus_DONE2;
    }
    const int ref = sEvtSlots[slotIndex].luaFuncRef;
    if (ref == LUA_NOREF) {
        return ApiStatus_DONE2;
    }

    ActiveEvtContext prev = sActiveEvt;
    sActiveEvt = { script, isInitialCall };

    lua_rawgeti(sL, LUA_REGISTRYINDEX, ref);
    lua_pushboolean(sL, isInitialCall ? 1 : 0);

    ApiStatus status = ApiStatus_DONE2;
    ArmInstructionLimit(sL);
    if (lua_pcall(sL, 1, 1, 0) != LUA_OK) {
        const char* err = lua_tostring(sL, -1);
        SPDLOG_ERROR("LuaRuntime: EVT API '{}' error: {}", sEvtSlots[slotIndex].name, err ? err : "(unknown)");
        lua_pop(sL, 1);
    } else {
        if (lua_isinteger(sL, -1)) {
            status = static_cast<ApiStatus>(lua_tointeger(sL, -1));
        }
        lua_pop(sL, 1);
    }

    sActiveEvt = prev;
    return status;
}

template <size_t N>
static ApiStatus LuaEvtTrampoline(Evt* script, bool isInitialCall) {
    return DispatchLuaEvtSlot(N, script, isInitialCall);
}

template <size_t... Is>
static constexpr std::array<RuntimeEvt::ApiFuncPtr, sizeof...(Is)> MakeTrampolineTable(std::index_sequence<Is...>) {
    return { &LuaEvtTrampoline<Is>... };
}

static constexpr auto sEvtTrampolines = MakeTrampolineTable(std::make_index_sequence<kMaxLuaEvtApis>{});

// ============================================================================
// Lua C API bindings: paperboat.*
// ============================================================================
static int Lua_Log(lua_State* L) {
    const char* msg = luaL_checkstring(L, 1);
    SPDLOG_INFO("[LuaMod] {}", msg);
    return 0;
}

static int Lua_GetCampaignId(lua_State* L) {
    const std::string id = ModManager::GetActiveCampaignId();
    lua_pushlstring(L, id.data(), id.size());
    return 1;
}

static int Lua_On(lua_State* L) {
    const char* eventName = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    sEventCallbacks[eventName].push_back(ref);
    return 0;
}

// paperboat.evt.*
static int Lua_EvtRegisterApi(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (sNextEvtSlot >= kMaxLuaEvtApis) {
        return luaL_error(L, "Exceeded maximum Lua EVT API registrations (%d)", static_cast<int>(kMaxLuaEvtApis));
    }
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    const size_t slot = sNextEvtSlot++;
    sEvtSlots[slot].name = name;
    sEvtSlots[slot].luaFuncRef = ref;
    RuntimeEvt::RegisterApiSymbol(name, sEvtTrampolines[slot]);
    SPDLOG_INFO("LuaRuntime: registered Lua EVT API '{}' (slot {})", name, slot);
    return 0;
}

static int Lua_EvtGetArg(lua_State* L) {
    if (sActiveEvt.script == nullptr || sActiveEvt.script->ptrReadPos == nullptr) {
        return luaL_error(L, "paperboat.evt.get_arg called outside an EVT API callback");
    }
    int idx = static_cast<int>(luaL_checkinteger(L, 1));
    // ptrReadPos points right after (op, argc, fnPtr); ptrReadPos[-2] is total argc including fnPtr.
    int maxArgs = static_cast<int>(sActiveEvt.script->ptrReadPos[-2]) - 1;
    if (maxArgs < 0) maxArgs = 0;
    if (maxArgs > 16) maxArgs = 16;
    if (idx < 0 || idx >= maxArgs) {
        return luaL_error(L, "EVT arg index out of range: %d (argc=%d)", idx, maxArgs);
    }
    s32 val = evt_get_variable(sActiveEvt.script, sActiveEvt.script->ptrReadPos[idx]);
    lua_pushinteger(L, val);
    return 1;
}

static int Lua_EvtSetArg(lua_State* L) {
    if (sActiveEvt.script == nullptr || sActiveEvt.script->ptrReadPos == nullptr) {
        return luaL_error(L, "paperboat.evt.set_arg called outside an EVT API callback");
    }
    int idx = static_cast<int>(luaL_checkinteger(L, 1));
    s32 val = static_cast<s32>(luaL_checkinteger(L, 2));
    int maxArgs = static_cast<int>(sActiveEvt.script->ptrReadPos[-2]) - 1;
    if (maxArgs < 0) maxArgs = 0;
    if (maxArgs > 16) maxArgs = 16;
    if (idx < 0 || idx >= maxArgs) {
        return luaL_error(L, "EVT arg index out of range: %d (argc=%d)", idx, maxArgs);
    }
    evt_set_variable(sActiveEvt.script, sActiveEvt.script->ptrReadPos[idx], val);
    return 0;
}

static int Lua_EvtGetVar(lua_State* L) {
    if (sActiveEvt.script == nullptr) {
        return luaL_error(L, "paperboat.evt.get_var called outside an EVT API callback");
    }
    int idx = static_cast<int>(luaL_checkinteger(L, 1));
    if (idx < 0 || idx >= 16) {
        return luaL_error(L, "LVar index out of range: %d", idx);
    }
    lua_pushinteger(L, sActiveEvt.script->varTable[idx]);
    return 1;
}

static int Lua_EvtSetVar(lua_State* L) {
    if (sActiveEvt.script == nullptr) {
        return luaL_error(L, "paperboat.evt.set_var called outside an EVT API callback");
    }
    int idx = static_cast<int>(luaL_checkinteger(L, 1));
    s32 val = static_cast<s32>(luaL_checkinteger(L, 2));
    if (idx < 0 || idx >= 16) {
        return luaL_error(L, "LVar index out of range: %d", idx);
    }
    sActiveEvt.script->varTable[idx] = val;
    return 0;
}

// paperboat.player.*
static int Lua_PlayerGetHP(lua_State* L) { lua_pushinteger(L, gPlayerData.curHP); return 1; }
static int Lua_PlayerSetHP(lua_State* L) {
    gPlayerData.curHP = static_cast<s8>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 0, 99));
    return 0;
}
static int Lua_PlayerGetMaxHP(lua_State* L) { lua_pushinteger(L, gPlayerData.curMaxHP); return 1; }
static int Lua_PlayerSetMaxHP(lua_State* L) {
    gPlayerData.curMaxHP = static_cast<s8>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 1, 99));
    return 0;
}
static int Lua_PlayerGetFP(lua_State* L) { lua_pushinteger(L, gPlayerData.curFP); return 1; }
static int Lua_PlayerSetFP(lua_State* L) {
    gPlayerData.curFP = static_cast<s8>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 0, 99));
    return 0;
}
static int Lua_PlayerGetMaxFP(lua_State* L) { lua_pushinteger(L, gPlayerData.curMaxFP); return 1; }
static int Lua_PlayerSetMaxFP(lua_State* L) {
    gPlayerData.curMaxFP = static_cast<s8>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 0, 99));
    return 0;
}
static int Lua_PlayerGetBP(lua_State* L) { lua_pushinteger(L, gPlayerData.maxBP); return 1; }
static int Lua_PlayerSetBP(lua_State* L) {
    gPlayerData.maxBP = static_cast<s8>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 0, 99));
    return 0;
}
static int Lua_PlayerGetCoins(lua_State* L) { lua_pushinteger(L, gPlayerData.coins); return 1; }
static int Lua_PlayerSetCoins(lua_State* L) {
    gPlayerData.coins = static_cast<s16>(std::clamp<lua_Integer>(luaL_checkinteger(L, 1), 0, 999));
    return 0;
}
static int Lua_PlayerGetLevel(lua_State* L) { lua_pushinteger(L, gPlayerData.level); return 1; }
static int Lua_PlayerGetStarPieces(lua_State* L) { lua_pushinteger(L, gPlayerData.starPieces); return 1; }
static int Lua_PlayerHasBadge(lua_State* L) {
    const s16 badgeId = static_cast<s16>(luaL_checkinteger(L, 1));
    bool equipped = false;
    for (int i = 0; i < ARRAY_COUNT(gPlayerData.equippedBadges); ++i) {
        if (gPlayerData.equippedBadges[i] == badgeId) {
            equipped = true;
            break;
        }
    }
    lua_pushboolean(L, equipped ? 1 : 0);
    return 1;
}

static int Lua_SaveGet(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    int32_t def = static_cast<int32_t>(luaL_optinteger(L, 2, 0));
    auto it = sSaveVars.find(key);
    lua_pushinteger(L, it != sSaveVars.end() ? it->second : def);
    return 1;
}

static int Lua_SaveSet(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    int32_t val = static_cast<int32_t>(luaL_checkinteger(L, 2));
    sSaveVars[key] = val;
    return 0;
}

static void OpenSandboxedLibraries(lua_State* L) {
    static const luaL_Reg kSafeLibs[] = {
        { LUA_GNAME, luaopen_base },
        { LUA_TABLIBNAME, luaopen_table },
        { LUA_STRLIBNAME, luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math },
        { LUA_UTF8LIBNAME, luaopen_utf8 },
        { nullptr, nullptr },
    };
    for (const luaL_Reg* lib = kSafeLibs; lib->func != nullptr; ++lib) {
        luaL_requiref(L, lib->name, lib->func, 1);
        lua_pop(L, 1);
    }
    // Strip file-loading and binary-bytecode globals to keep the sandbox strict.
    lua_pushnil(L);
    lua_setglobal(L, "dofile");
    lua_pushnil(L);
    lua_setglobal(L, "loadfile");
    lua_pushnil(L);
    lua_setglobal(L, "load");
    lua_getglobal(L, "string");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        lua_setfield(L, -2, "dump");
    }
    lua_pop(L, 1);
}

static void RegisterPaperboatApi(lua_State* L) {
    lua_newtable(L);

    lua_pushcfunction(L, Lua_Log);
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, Lua_GetCampaignId);
    lua_setfield(L, -2, "get_campaign_id");
    lua_pushcfunction(L, Lua_On);
    lua_setfield(L, -2, "on");

    // paperboat.evt
    lua_newtable(L);
    lua_pushcfunction(L, Lua_EvtRegisterApi);
    lua_setfield(L, -2, "register_api");
    lua_pushcfunction(L, Lua_EvtGetArg);
    lua_setfield(L, -2, "get_arg");
    lua_pushcfunction(L, Lua_EvtSetArg);
    lua_setfield(L, -2, "set_arg");
    lua_pushcfunction(L, Lua_EvtGetVar);
    lua_setfield(L, -2, "get_var");
    lua_pushcfunction(L, Lua_EvtSetVar);
    lua_setfield(L, -2, "set_var");
    lua_pushinteger(L, ApiStatus_BLOCK);
    lua_setfield(L, -2, "BLOCK");
    lua_pushinteger(L, ApiStatus_DONE2);
    lua_setfield(L, -2, "DONE2");
    lua_setfield(L, -2, "evt");

    // paperboat.player
    lua_newtable(L);
    lua_pushcfunction(L, Lua_PlayerGetHP); lua_setfield(L, -2, "get_hp");
    lua_pushcfunction(L, Lua_PlayerSetHP); lua_setfield(L, -2, "set_hp");
    lua_pushcfunction(L, Lua_PlayerGetMaxHP); lua_setfield(L, -2, "get_max_hp");
    lua_pushcfunction(L, Lua_PlayerSetMaxHP); lua_setfield(L, -2, "set_max_hp");
    lua_pushcfunction(L, Lua_PlayerGetFP); lua_setfield(L, -2, "get_fp");
    lua_pushcfunction(L, Lua_PlayerSetFP); lua_setfield(L, -2, "set_fp");
    lua_pushcfunction(L, Lua_PlayerGetMaxFP); lua_setfield(L, -2, "get_max_fp");
    lua_pushcfunction(L, Lua_PlayerSetMaxFP); lua_setfield(L, -2, "set_max_fp");
    lua_pushcfunction(L, Lua_PlayerGetBP); lua_setfield(L, -2, "get_bp");
    lua_pushcfunction(L, Lua_PlayerSetBP); lua_setfield(L, -2, "set_bp");
    lua_pushcfunction(L, Lua_PlayerGetCoins); lua_setfield(L, -2, "get_coins");
    lua_pushcfunction(L, Lua_PlayerSetCoins); lua_setfield(L, -2, "set_coins");
    lua_pushcfunction(L, Lua_PlayerGetLevel); lua_setfield(L, -2, "get_level");
    lua_pushcfunction(L, Lua_PlayerGetStarPieces); lua_setfield(L, -2, "get_star_pieces");
    lua_pushcfunction(L, Lua_PlayerHasBadge); lua_setfield(L, -2, "has_badge");
    lua_setfield(L, -2, "player");

    // paperboat.save (persistent per-slot modVars stored in fileN.json)
    lua_newtable(L);
    lua_pushcfunction(L, Lua_SaveGet); lua_setfield(L, -2, "get");
    lua_pushcfunction(L, Lua_SaveSet); lua_setfield(L, -2, "set");
    lua_setfield(L, -2, "save");

    lua_setglobal(L, "paperboat");
}

// ============================================================================
// GameEvent -> Lua dispatcher helpers
// ============================================================================
static void DispatchVoidStringEvent(const char* name, const char* arg) {
    std::lock_guard<std::mutex> lock(sMutex);
    if (sL == nullptr) return;
    auto it = sEventCallbacks.find(name);
    if (it == sEventCallbacks.end()) return;
    // Snapshot refs so callbacks registering new listeners via paperboat.on() cannot invalidate iterators.
    const std::vector<int> refs = it->second;
    for (int ref : refs) {
        lua_rawgeti(sL, LUA_REGISTRYINDEX, ref);
        lua_pushstring(sL, arg != nullptr ? arg : "");
        ArmInstructionLimit(sL);
        if (lua_pcall(sL, 1, 0, 0) != LUA_OK) {
            SPDLOG_ERROR("LuaRuntime: '{}' callback error: {}", name, lua_tostring(sL, -1));
            lua_pop(sL, 1);
        }
    }
}

static void DispatchMutateIntEvent(const char* name, int32_t* value, int32_t extra1 = 0, int32_t extra2 = 0, int numExtra = 0) {
    std::lock_guard<std::mutex> lock(sMutex);
    if (sL == nullptr || value == nullptr) return;
    auto it = sEventCallbacks.find(name);
    if (it == sEventCallbacks.end()) return;
    const std::vector<int> refs = it->second;
    for (int ref : refs) {
        lua_rawgeti(sL, LUA_REGISTRYINDEX, ref);
        int nargs = 1;
        if (numExtra >= 1) { lua_pushinteger(sL, extra1); ++nargs; }
        if (numExtra >= 2) { lua_pushinteger(sL, extra2); ++nargs; }
        lua_pushinteger(sL, *value);
        ArmInstructionLimit(sL);
        if (lua_pcall(sL, nargs, 1, 0) != LUA_OK) {
            SPDLOG_ERROR("LuaRuntime: '{}' callback error: {}", name, lua_tostring(sL, -1));
            lua_pop(sL, 1);
        } else {
            if (lua_isinteger(sL, -1)) {
                *value = static_cast<int32_t>(lua_tointeger(sL, -1));
            }
            lua_pop(sL, 1);
        }
    }
}

void RegisterEventHooks() {
    if (sHooksRegistered) {
        return;
    }
    sHooksRegistered = true;

    REGISTER_LISTENER(OnMapLoad, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        DispatchVoidStringEvent("on_map_load", ((OnMapLoad*) e)->mapName);
    });
    REGISTER_LISTENER(OnMapReady, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        DispatchVoidStringEvent("on_map_ready", ((OnMapReady*) e)->mapName);
    });
    REGISTER_LISTENER(OnPlayerDamageReceived, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        DispatchMutateIntEvent("on_player_damage_received", ((OnPlayerDamageReceived*) e)->damage);
    });
    REGISTER_LISTENER(OnEnemyAttackDamage, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        auto* ev = (OnEnemyAttackDamage*) e;
        int32_t actorType = (ev->attacker && ev->attacker->actorBlueprint) ? ev->attacker->actorBlueprint->type : -1;
        DispatchMutateIntEvent("on_enemy_attack_damage", ev->damage, actorType, 0, 1);
    });
    REGISTER_LISTENER(OnPartnerAttackDamage, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        auto* ev = (OnPartnerAttackDamage*) e;
        int32_t partnerType = ev->partner ? ev->partner->actorType : -1;
        int32_t targetType = (ev->target && ev->target->actorBlueprint) ? ev->target->actorBlueprint->type : -1;
        DispatchMutateIntEvent("on_partner_attack_damage", ev->damage, partnerType, targetType, 2);
    });
    REGISTER_LISTENER(OnActorDefenseCheck, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        auto* ev = (OnActorDefenseCheck*) e;
        int32_t actorType = (ev->target && ev->target->actorBlueprint) ? ev->target->actorBlueprint->type : -1;
        DispatchMutateIntEvent("on_actor_defense_check", ev->defense, actorType, ev->elementFlags, 2);
    });
    REGISTER_LISTENER(OnStarPointDrop, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        DispatchMutateIntEvent("on_star_point_drop", ((OnStarPointDrop*) e)->count);
    });
    REGISTER_LISTENER(OnCoinDrop, EVENT_PRIORITY_NORMAL, [](IEvent* e) {
        DispatchMutateIntEvent("on_coin_drop", ((OnCoinDrop*) e)->count);
    });
}

void Shutdown() {
    std::lock_guard<std::mutex> lock(sMutex);
    ClearLuaStateLocked();
}

bool ExecuteString(const std::string& code, const std::string& chunkName, std::string* error) {
    std::lock_guard<std::mutex> lock(sMutex);
    if (sL == nullptr) {
        sL = luaL_newstate();
        if (sL == nullptr) {
            if (error) *error = "Failed to allocate Lua state";
            return false;
        }
        OpenSandboxedLibraries(sL);
        RegisterPaperboatApi(sL);
    }

    if (luaL_loadbufferx(sL, code.data(), code.size(), chunkName.c_str(), "t") != LUA_OK) {
        const char* err = lua_tostring(sL, -1);
        if (error) *error = err ? err : "Lua syntax error";
        lua_pop(sL, 1);
        return false;
    }

    ArmInstructionLimit(sL);
    if (lua_pcall(sL, 0, 0, 0) != LUA_OK) {
        const char* err = lua_tostring(sL, -1);
        if (error) *error = err ? err : "Lua runtime error";
        lua_pop(sL, 1);
        return false;
    }
    return true;
}

void LoadFromActiveCampaign() {
    Shutdown();

    const ModManager::ModManifest* campaign = ModManager::GetActiveCampaign();
    if (campaign == nullptr || campaign->scriptEntry.empty()) {
        return;
    }

    std::string scriptText;
    if (!ModManager::ReadActiveCampaignFile(campaign->scriptEntry, &scriptText)) {
        SPDLOG_WARN("LuaRuntime: campaign '{}' missing script entry '{}'", campaign->id, campaign->scriptEntry);
        return;
    }

    std::string error;
    if (!ExecuteString(scriptText, "@" + campaign->scriptEntry, &error)) {
        SPDLOG_ERROR("LuaRuntime: failed to run '{}': {}", campaign->scriptEntry, error);
        Shutdown();
        return;
    }

    SPDLOG_INFO("LuaRuntime: loaded '{}' ({} custom EVT APIs registered)", campaign->scriptEntry, sNextEvtSlot);
}

bool IsActive() {
    std::lock_guard<std::mutex> lock(sMutex);
    return sL != nullptr;
}

size_t CountRegisteredEvtApis() {
    std::lock_guard<std::mutex> lock(sMutex);
    return sNextEvtSlot;
}

void SetSaveVar(const std::string& key, int32_t value) {
    std::lock_guard<std::mutex> lock(sMutex);
    sSaveVars[key] = value;
}

int32_t GetSaveVar(const std::string& key, int32_t defaultValue) {
    std::lock_guard<std::mutex> lock(sMutex);
    auto it = sSaveVars.find(key);
    return it != sSaveVars.end() ? it->second : defaultValue;
}

void ClearSaveVars() {
    std::lock_guard<std::mutex> lock(sMutex);
    sSaveVars.clear();
}

const std::unordered_map<std::string, int32_t>& GetAllSaveVars() {
    return sSaveVars;
}

} // namespace LuaRuntime
