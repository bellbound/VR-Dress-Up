#pragma once

#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include "log.h"
#include "dressup/MenuScale.h"

class Settings
{
public:
    static Settings* GetSingleton()
    {
        static Settings instance;
        return &instance;
    }

    // Load settings from INI file
    void Load()
    {
        // Build INI path: Data\SKSE\Plugins\DressUpVR.ini
        char pathBuffer[MAX_PATH];
        GetModuleFileNameA(nullptr, pathBuffer, MAX_PATH);
        std::string exePath(pathBuffer);
        std::string dataPath = exePath.substr(0, exePath.rfind('\\')) + "\\Data\\SKSE\\Plugins\\DressUpVR.ini";
        m_iniPath = dataPath;

        // [Debug] section - read first so everything below is written at the chosen level
        m_logLevel = ReadString("Debug", "sLogLevel", "info");
        const auto level = ParseLogLevel(m_logLevel);
        SetLogLevel(level);

        spdlog::info("Settings: Loading from '{}'", m_iniPath);
        spdlog::info("Settings: sLogLevel = {}", m_logLevel);
        // A misspelt level would otherwise look like it took effect, and the report that
        // came back would quietly be at the wrong level.
        if (!IsKnownLogLevel(m_logLevel)) {
            spdlog::warn("Settings: sLogLevel = '{}' is not one of trace/debug/info/warn/"
                "error/off, using info", m_logLevel);
        }

        // [General] section
        m_enableModGallery = GetPrivateProfileIntA("General", "bEnableModGallery", 0, m_iniPath.c_str()) != 0;
        m_enableCategoryGallery = GetPrivateProfileIntA("General", "bEnableCategoryGallery", 1, m_iniPath.c_str()) != 0;

        // [Menu] section
        m_menuScale = ReadClampedFloat("Menu", "fMenuScale", 1.0f, MenuScale::kMin, MenuScale::kMax);

        // [Outfit] section
        m_useOutfitBackend = GetPrivateProfileIntA("Outfit", "bUseOutfitBackend", 1, m_iniPath.c_str()) != 0;
        m_outfitBackendUniqueOnly = GetPrivateProfileIntA("Outfit", "bOutfitBackendUniqueOnly", 1, m_iniPath.c_str()) != 0;
        m_severActionsCompat = GetPrivateProfileIntA("Outfit", "bSeverActionsCompat", 1, m_iniPath.c_str()) != 0;

        // [Reapply] section
        m_reapplyOnExternalChange =
            GetPrivateProfileIntA("Reapply", "bReapplyOnExternalChange", 1, m_iniPath.c_str()) != 0;
        m_reapplyDelayMs = ReadClamped("Reapply", "iReapplyDelayMs", 750, 100, 10000);
        m_reapplySustainedIntervalSec = ReadClamped("Reapply", "iReapplySustainedIntervalSec", 10, 1, 600);
        m_reapplyBurstAllowance = ReadClamped("Reapply", "iReapplyBurstAllowance", 5, 1, 100);
        m_reapplyMaxIntervalSec = ReadClamped("Reapply", "iReapplyMaxIntervalSec", 60, 5, 3600);

        // [Undress] section
        m_allowUndress = GetPrivateProfileIntA("Undress", "bAllowUndress", 1, m_iniPath.c_str()) != 0;
        m_undressWindowMs = ReadClamped("Undress", "iUndressWindowMs", 1000, 250, 10000);

        spdlog::info("Settings: bEnableModGallery = {}", m_enableModGallery);
        spdlog::info("Settings: bEnableCategoryGallery = {}", m_enableCategoryGallery);
        spdlog::info("Settings: fMenuScale = {:.2f}", m_menuScale);
        spdlog::info("Settings: bUseOutfitBackend = {}", m_useOutfitBackend);
        spdlog::info("Settings: bOutfitBackendUniqueOnly = {}", m_outfitBackendUniqueOnly);
        spdlog::info("Settings: bSeverActionsCompat = {}", m_severActionsCompat);
        spdlog::info("Settings: bReapplyOnExternalChange = {}", m_reapplyOnExternalChange);
        spdlog::info("Settings: iReapplyDelayMs = {}", m_reapplyDelayMs);
        spdlog::info("Settings: iReapplySustainedIntervalSec = {}", m_reapplySustainedIntervalSec);
        spdlog::info("Settings: iReapplyBurstAllowance = {}", m_reapplyBurstAllowance);
        spdlog::info("Settings: iReapplyMaxIntervalSec = {}", m_reapplyMaxIntervalSec);
        spdlog::info("Settings: bAllowUndress = {}", m_allowUndress);
        spdlog::info("Settings: iUndressWindowMs = {}", m_undressWindowMs);
    }

    // Accessors
    bool IsModGalleryEnabled() const { return m_enableModGallery; }
    bool IsCategoryGalleryEnabled() const { return m_enableCategoryGallery; }
    float GetMenuScale() const { return m_menuScale; }
    bool IsOutfitBackendEnabled() const { return m_useOutfitBackend; }
    bool IsOutfitBackendUniqueOnly() const { return m_outfitBackendUniqueOnly; }
    bool IsSeverActionsCompatEnabled() const { return m_severActionsCompat; }

    bool IsReapplyOnExternalChangeEnabled() const { return m_reapplyOnExternalChange; }
    std::int32_t GetReapplyDelayMs() const { return m_reapplyDelayMs; }
    std::int32_t GetReapplySustainedIntervalSec() const { return m_reapplySustainedIntervalSec; }
    std::int32_t GetReapplyBurstAllowance() const { return m_reapplyBurstAllowance; }
    std::int32_t GetReapplyMaxIntervalSec() const { return m_reapplyMaxIntervalSec; }

    bool IsAllowUndressEnabled() const { return m_allowUndress; }
    std::int32_t GetUndressWindowMs() const { return m_undressWindowMs; }

private:
    Settings() = default;
    ~Settings() = default;
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;

    // A hand-edited INI is the only way these are ever set, so a typo has to land on a
    // usable value rather than on a zero delay or an hour between attempts.
    std::int32_t ReadClamped(const char* section, const char* key,
                             std::int32_t fallback, std::int32_t lo, std::int32_t hi) const
    {
        const auto raw = static_cast<std::int32_t>(
            GetPrivateProfileIntA(section, key, fallback, m_iniPath.c_str()));
        const auto clamped = std::clamp(raw, lo, hi);
        if (clamped != raw) {
            spdlog::warn("Settings: {} = {} is out of range [{}, {}], using {}",
                key, raw, lo, hi, clamped);
        }
        return clamped;
    }

    // Same job as ReadClamped for a fractional setting. There is no GetPrivateProfileFloat,
    // so the value comes back as text; anything that is not a number at all - an empty key,
    // a stray word - leaves the fallback in place rather than reading as zero, which for a
    // scale would shrink the menu out of existence.
    float ReadClampedFloat(const char* section, const char* key,
                           float fallback, float lo, float hi) const
    {
        char buffer[64]{};
        GetPrivateProfileStringA(section, key, "", buffer, sizeof(buffer), m_iniPath.c_str());

        char* end = nullptr;
        const float raw = std::strtof(buffer, &end);
        if (end == buffer) {
            if (buffer[0] != 0) {
                spdlog::warn("Settings: {} = '{}' is not a number, using {}", key, buffer, fallback);
            }
            return fallback;
        }

        const float clamped = std::clamp(raw, lo, hi);
        if (clamped != raw) {
            spdlog::warn("Settings: {} = {} is out of range [{}, {}], using {}",
                key, raw, lo, hi, clamped);
        }
        return clamped;
    }

    std::string ReadString(const char* section, const char* key, const char* fallback) const
    {
        char buffer[64]{};
        GetPrivateProfileStringA(section, key, fallback, buffer, sizeof(buffer), m_iniPath.c_str());
        return buffer;
    }

    std::string m_iniPath;

    // [Debug]
    std::string m_logLevel = "info";  // trace | debug | info | warn | error | off

    // [Menu]
    float m_menuScale = 1.0f;  // One multiplier over every distance the menu is built from

    // [General]
    bool m_enableModGallery = false;      // Default: disabled
    bool m_enableCategoryGallery = true;  // Browse by item kind (boots, wigs, ...) across all mods

    // [Outfit]
    bool m_useOutfitBackend = true;         // Assign a real Outfit form on lock (SPID handoff)
    bool m_outfitBackendUniqueOnly = true;  // Skip NPCs whose base record is shared between copies
    bool m_severActionsCompat = true;       // Exclude locked NPCs from the SeverActions outfit system

    // [Reapply] - defending a locked look against whatever else changes it
    bool m_reapplyOnExternalChange = true;      // Put the locked outfit back when something else strips it
    std::int32_t m_reapplyDelayMs = 750;        // Wait this long first, so one burst is one reapply
    std::int32_t m_reapplySustainedIntervalSec = 10;  // Sustained rate we are willing to keep up
    std::int32_t m_reapplyBurstAllowance = 5;   // Reapplies allowed back-to-back before that rate matters
    std::int32_t m_reapplyMaxIntervalSec = 60;  // Slowest we ever reapply, once we conclude we are in a tug-of-war

    // [Undress] - letting another mod take a locked NPC's clothes off
    bool m_allowUndress = true;              // Accept an undress-only change instead of fighting it
    std::int32_t m_undressWindowMs = 1000;   // How long to watch before deciding which way the change went
};
