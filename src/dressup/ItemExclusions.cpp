#include "ItemExclusions.h"
#include "FormKeyUtil.h"
#include "../log.h"

#include <nlohmann/json.hpp>

#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace
{
    constexpr const char* kExclusionDir = "Data\\SKSE\\Plugins\\VRDressup\\Exclusions";

    std::filesystem::path GetExclusionDirectory()
    {
        char pathBuffer[MAX_PATH]{};
        GetModuleFileNameA(nullptr, pathBuffer, MAX_PATH);
        std::string exePath(pathBuffer);
        return std::filesystem::path(exePath.substr(0, exePath.rfind('\\'))) / kExclusionDir;
    }

    // Collect a field that may be written as one string or as a list of them, under any of
    // the spellings people reach for first. Singular and plural both work because a config
    // file that quietly ignores "formKey" when it wanted "formKeys" is a bug report.
    void CollectStrings(const nlohmann::json& node, std::initializer_list<const char*> keys,
        std::vector<std::string>& out)
    {
        const auto add = [&out](const nlohmann::json& entry) {
            if (!entry.is_string()) return;
            auto value = entry.get<std::string>();
            if (!value.empty()) out.push_back(std::move(value));
        };

        for (const char* key : keys) {
            auto it = node.find(key);
            if (it == node.end()) continue;

            if (it->is_string()) {
                add(*it);
            } else if (it->is_array()) {
                for (const auto& entry : *it) add(entry);
            }
        }
    }
}

const RE::TESFile* ItemExclusions::FindLoadedFile(std::string_view fileName)
{
    auto* handler = RE::TESDataHandler::GetSingleton();
    if (!handler) return nullptr;

    for (const auto* candidate : handler->files) {
        if (!candidate) continue;
        const auto candidateName = candidate->GetFilename();
        if (candidateName.size() == fileName.size() &&
            _strnicmp(candidateName.data(), fileName.data(), fileName.size()) == 0) {
            return candidate;
        }
    }
    return nullptr;
}

bool ItemExclusions::BuildPluginMask(const std::string& fileName, PluginMask& out)
{
    auto* handler = RE::TESDataHandler::GetSingleton();
    if (!handler) return false;

    const RE::TESFile* file = FindLoadedFile(fileName);
    if (!file) return false;

    // Light plugins share the 0xFE byte and are told apart by bits 12-23. Whether the
    // runtime has an ESL space at all is asked of the runtime, not of IsVR(): stock Skyrim
    // VR has none, and there 0xFE is an ordinary compile index. See FormKeyUtil, which
    // takes the same care for the same reason.
    if (file->compileIndex == 0xFE && handler->GetLoadedLightModCount() > 0) {
        out.mask = 0xFFFFF000u;
        out.prefix = 0xFE000000u |
            (static_cast<RE::FormID>(file->smallFileCompileIndex) << 12);
    } else {
        out.mask = 0xFF000000u;
        out.prefix = static_cast<RE::FormID>(file->compileIndex) << 24;
    }

    out.name = fileName;
    return true;
}

void ItemExclusions::ResolveEditorIDs(const std::vector<std::string>& editorIDs)
{
    if (editorIDs.empty()) return;

    auto* handler = RE::TESDataHandler::GetSingleton();
    if (!handler) return;

    const auto scan = [&](auto& formArray) {
        for (auto* form : formArray) {
            if (!form) continue;
            const char* editorID = form->GetFormEditorID();
            if (!editorID || !editorID[0]) continue;

            for (const auto& wanted : editorIDs) {
                if (_stricmp(editorID, wanted.c_str()) != 0) continue;
                m_formIDs.insert(form->GetFormID());
                spdlog::info("ItemExclusions: editor ID '{}' is 0x{:08X} ('{}')", wanted,
                    form->GetFormID(), form->GetName() ? form->GetName() : "");
            }
        }
    };

    scan(handler->GetFormArray<RE::TESObjectARMO>());
    scan(handler->GetFormArray<RE::TESObjectWEAP>());
}

void ItemExclusions::Load()
{
    std::vector<std::string> formKeys;
    std::vector<std::string> editorIDs;
    std::vector<std::string> plugins;

    const auto dir = GetExclusionDirectory();
    std::error_code ec;

    if (!std::filesystem::is_directory(dir, ec)) {
        // Not an error: most load orders have nothing to protect, and the folder only
        // exists because somebody wanted something in it.
        spdlog::info("ItemExclusions: no '{}' folder, nothing is excluded", dir.string());
    } else {
        std::size_t fileCount = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file()) continue;

            const auto& path = entry.path();
            if (_stricmp(path.extension().string().c_str(), ".json") != 0) continue;

            const std::string fileName = path.filename().string();
            ++fileCount;

            std::ifstream stream(path);
            if (!stream) {
                spdlog::error("ItemExclusions: could not open '{}'", fileName);
                continue;
            }

            nlohmann::json parsed;
            try {
                stream >> parsed;
            } catch (const std::exception& e) {
                spdlog::error("ItemExclusions: '{}' is not valid JSON: {}", fileName, e.what());
                continue;
            }

            // A file may hold one rule, a list of them, or {"exclusions": [ ... ]} - the
            // same three shapes the category files take.
            const nlohmann::json* list = &parsed;
            nlohmann::json wrapper;
            if (parsed.is_object() && parsed.contains("exclusions")) {
                list = &parsed["exclusions"];
            } else if (parsed.is_object()) {
                wrapper = nlohmann::json::array({parsed});
                list = &wrapper;
            }

            if (!list->is_array()) {
                spdlog::error("ItemExclusions: '{}' is neither a rule nor a list of rules",
                    fileName);
                continue;
            }

            for (const auto& node : *list) {
                if (!node.is_object()) continue;

                auto enabled = node.find("enabled");
                if (enabled != node.end() && enabled->is_boolean() && !enabled->get<bool>()) {
                    continue;
                }

                CollectStrings(node, {"formKey", "formKeys"}, formKeys);
                CollectStrings(node, {"editorID", "editorIDs", "editorId", "editorIds"},
                    editorIDs);
                CollectStrings(node, {"plugin", "plugins", "esp", "esps"}, plugins);
            }
        }

        spdlog::info("ItemExclusions: read {} file(s) from '{}'", fileCount, dir.string());
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    m_formIDs.clear();
    m_pluginMasks.clear();

    for (const auto& key : formKeys) {
        // Asked before resolving, because ResolveToRuntimeFormID warns about a plugin it
        // cannot find and there is nothing to warn about here - see the note on Load.
        const auto parsed = Persistence::FormKeyUtil::ParseFormKey(key);
        if (!parsed || !FindLoadedFile(parsed->pluginName)) continue;

        const RE::FormID runtimeID = Persistence::FormKeyUtil::ResolveToRuntimeFormID(key);
        if (runtimeID == 0) continue;

        m_formIDs.insert(runtimeID);

        auto* form = RE::TESForm::LookupByID(runtimeID);
        spdlog::info("ItemExclusions: {} -> 0x{:08X} ('{}')", key, runtimeID,
            (form && form->GetName()) ? form->GetName() : "");
    }

    for (const auto& name : plugins) {
        PluginMask mask;
        if (!BuildPluginMask(name, mask)) continue;

        const bool duplicate = std::any_of(m_pluginMasks.begin(), m_pluginMasks.end(),
            [&mask](const PluginMask& existing) {
                return existing.mask == mask.mask && existing.prefix == mask.prefix;
            });
        if (duplicate) continue;

        spdlog::info("ItemExclusions: every item from '{}' is protected (FormID & 0x{:08X} "
            "== 0x{:08X})", mask.name, mask.mask, mask.prefix);
        m_pluginMasks.push_back(std::move(mask));
    }

    ResolveEditorIDs(editorIDs);

    m_any.store(!m_formIDs.empty() || !m_pluginMasks.empty(), std::memory_order_relaxed);

    if (m_any.load(std::memory_order_relaxed)) {
        spdlog::info("ItemExclusions: protecting {} item(s) and {} whole plugin(s) from "
            "outfit enforcement", m_formIDs.size(), m_pluginMasks.size());
    } else {
        spdlog::info("ItemExclusions: nothing excluded");
    }
}
