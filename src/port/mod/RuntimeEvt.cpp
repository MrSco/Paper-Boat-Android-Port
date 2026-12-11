#include "RuntimeEvt.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstring>
#include <memory>
#include <unordered_map>

#include "common.h"

using nlohmann::json;

namespace RuntimeEvt {

#include "RuntimeEvtSymbols.inc"

struct LoadedScript {
    std::string name;
    std::vector<Bytecode> bytecode;
};

struct LoadedBuffer {
    std::string name;
    std::vector<s32> words;
};

struct PendingReloc {
    std::string scriptName;
    size_t wordIndex = 0;
    std::string kind;   // "api", "script", "data"
    std::string target;
};

static bool sInitialized = false;
static std::unordered_map<std::string, ApiFuncPtr> sApiSymbols;
static std::unordered_map<std::string, std::unique_ptr<LoadedScript>> sScripts;
static std::unordered_map<std::string, std::unique_ptr<LoadedBuffer>> sBuffers;

// Fallback stub invoked if an unresolved API_CALLABLE is called at runtime.
static ApiStatus UnresolvedModApiStub(Evt* script, bool isInitialCall) {
    (void) script;
    (void) isInitialCall;
    return ApiStatus_DONE2;
}

void RegisterApiSymbol(const std::string& name, ApiFuncPtr fn) {
    if (!name.empty() && fn != nullptr) {
        sApiSymbols[name] = fn;
    }
}

ApiFuncPtr LookupApiSymbol(const std::string& name) {
    auto it = sApiSymbols.find(name);
    return it != sApiSymbols.end() ? it->second : nullptr;
}

size_t CountRegisteredSymbols() {
    return sApiSymbols.size();
}

void Init() {
    if (sInitialized) {
        return;
    }
    sInitialized = true;

    // Core fallback symbol always available to converted scripts.
    RegisterApiSymbol("__unresolved__", UnresolvedModApiStub);
    RegisterCoreApiSymbols();
    SPDLOG_INFO("RuntimeEvt: initialized ({} registered API_CALLABLE symbols)", sApiSymbols.size());
}

void ClearLoadedBundles() {
    sScripts.clear();
    sBuffers.clear();
}

bool LoadBundleJson(const std::string& jsonText, std::string* error) {
    Init();

    json root;
    try {
        root = json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) {
            *error = std::string("Invalid pbevt JSON: ") + ex.what();
        }
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "paperboat-evt-bundle") {
        if (error) {
            *error = "Invalid format (expected 'paperboat-evt-bundle')";
        }
        return false;
    }

    // 1. Allocate data buffers first so script relocs can bind to stable pointers.
    if (root.contains("buffers") && root["buffers"].is_object()) {
        for (const auto& [bufName, arr] : root["buffers"].items()) {
            if (!arr.is_array()) {
                continue;
            }
            auto buf = std::make_unique<LoadedBuffer>();
            buf->name = bufName;
            buf->words.reserve(arr.size());
            for (const auto& item : arr) {
                if (item.is_number_integer()) {
                    buf->words.push_back(static_cast<s32>(item.get<int64_t>()));
                }
            }
            sBuffers[bufName] = std::move(buf);
        }
    }

    // 2. Allocate all scripts and widen 32-bit portable words into 64-bit Bytecode.
    std::vector<PendingReloc> pending;
    if (root.contains("scripts") && root["scripts"].is_object()) {
        for (const auto& [scriptName, obj] : root["scripts"].items()) {
            if (!obj.is_object() || !obj.contains("words") || !obj["words"].is_array()) {
                continue;
            }

            auto script = std::make_unique<LoadedScript>();
            script->name = scriptName;
            const auto& words = obj["words"];
            script->bytecode.reserve(words.size() + 2);
            for (const auto& w : words) {
                if (w.is_number_integer()) {
                    // Sign-extend 32-bit EVT immediates/vars into intptr_t (preserves LVar/GVar negative tags).
                    int32_t w32 = static_cast<int32_t>(w.get<int64_t>());
                    script->bytecode.push_back(static_cast<Bytecode>(w32));
                }
            }
            // Guarantee EVT_OP_END termination.
            if (script->bytecode.empty() || script->bytecode.back() != EVT_OP_END) {
                script->bytecode.push_back(EVT_OP_END);
                script->bytecode.push_back(0);
            }

            if (obj.contains("relocs") && obj["relocs"].is_array()) {
                for (const auto& r : obj["relocs"]) {
                    if (!r.is_object()) {
                        continue;
                    }
                    PendingReloc rel;
                    rel.scriptName = scriptName;
                    rel.wordIndex = r.value("wordIndex", static_cast<size_t>(0));
                    rel.kind = r.value("kind", "");
                    rel.target = r.value("target", "");
                    pending.push_back(std::move(rel));
                }
            }

            sScripts[scriptName] = std::move(script);
        }
    }

    // 3. Patch 64-bit host pointers for all relocations.
    size_t unresolvedCount = 0;
    for (const auto& rel : pending) {
        auto sit = sScripts.find(rel.scriptName);
        if (sit == sScripts.end() || rel.wordIndex >= sit->second->bytecode.size()) {
            SPDLOG_WARN("RuntimeEvt: out-of-range reloc in '{}' at word {}", rel.scriptName, rel.wordIndex);
            continue;
        }

        if (rel.kind == "api") {
            ApiFuncPtr fn = LookupApiSymbol(rel.target);
            if (fn == nullptr) {
                ++unresolvedCount;
                SPDLOG_WARN("RuntimeEvt: unresolved API_CALLABLE '{}' in '{}', binding stub", rel.target,
                            rel.scriptName);
                fn = UnresolvedModApiStub;
            }
            sit->second->bytecode[rel.wordIndex] = reinterpret_cast<Bytecode>(fn);
        } else if (rel.kind == "script") {
            auto tit = sScripts.find(rel.target);
            if (tit != sScripts.end()) {
                sit->second->bytecode[rel.wordIndex] = reinterpret_cast<Bytecode>(tit->second->bytecode.data());
            } else {
                ++unresolvedCount;
                SPDLOG_WARN("RuntimeEvt: unresolved script target '{}' in '{}'", rel.target, rel.scriptName);
            }
        } else if (rel.kind == "data") {
            auto bit = sBuffers.find(rel.target);
            if (bit != sBuffers.end()) {
                sit->second->bytecode[rel.wordIndex] = reinterpret_cast<Bytecode>(bit->second->words.data());
            } else {
                ++unresolvedCount;
                SPDLOG_WARN("RuntimeEvt: unresolved data buffer '{}' in '{}'", rel.target, rel.scriptName);
            }
        }
    }

    SPDLOG_INFO("RuntimeEvt: loaded {} scripts, {} buffers ({} relocs, {} unresolved)", sScripts.size(),
                sBuffers.size(), pending.size(), unresolvedCount);
    return true;
}

EvtScript* GetScript(const std::string& name) {
    auto it = sScripts.find(name);
    if (it == sScripts.end() || it->second->bytecode.empty()) {
        return nullptr;
    }
    return reinterpret_cast<EvtScript*>(it->second->bytecode.data());
}

size_t CountLoadedScripts() {
    return sScripts.size();
}

} // namespace RuntimeEvt
