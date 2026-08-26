#pragma once

#include <RE/Skyrim.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Items the outfit system is not allowed to take off.
//
// Everything Dress Up does to an NPC's gear is a bulk operation - an outfit swap strips
// whatever the new outfit does not name, an undress strips almost everything, the weapon
// lock empties their hands - and there are pieces no bulk operation should ever touch:
// a quest item, a chastity belt somebody else's mod put on, a body-slot piece owned by a
// framework. Devious Devices and TNG body parts are already special-cased in code because
// we know what they are; this is the same protection made configurable, for the pieces
// only the player knows about.
//
// The list is read from Data\SKSE\Plugins\VRDressup\Exclusions\*.json at data load. An
// item can be named three ways:
//
//   "formKeys":  ["0x10C0E3~Skyrim.esm"]   one item, load-order independent
//   "editorIDs": ["DDx_ChastityBeltEbonite"] one item, by editor ID
//   "plugins":   ["Devious Devices - Assets.esm"] every item from that plugin
//
// A protected item is still an ordinary item in every other respect: the player can take
// it off by hand in the menu, and an outfit that names it still puts it on. The guarantee
// is only that nothing we do *in bulk* removes it.
class ItemExclusions
{
public:
    static ItemExclusions* GetSingleton()
    {
        static ItemExclusions instance;
        return &instance;
    }

    // Read every .json under the Exclusions folder and resolve it against the load order.
    // Call once data is loaded; safe to call again to pick up an edited file.
    //
    // An entry naming something this load order does not have is skipped without a word.
    // These files are written to be shipped - a rule for Devious Devices is worth keeping
    // whether or not DD is installed today - so "not installed" is the ordinary case and
    // not something to report.
    void Load();

    // Is this form one the bulk operations must leave alone?
    //
    // Called from the strip loops, which run per worn item per operation, so the common
    // case of an empty list costs one relaxed atomic load and nothing else.
    bool IsProtected(const RE::TESForm* form) const
    {
        if (!m_any.load(std::memory_order_relaxed) || !form) return false;
        return Lookup(form->GetFormID());
    }

    bool IsProtected(RE::FormID formID) const
    {
        if (!m_any.load(std::memory_order_relaxed) || formID == 0) return false;
        return Lookup(formID);
    }

    // Whether anything at all is excluded. Lets a caller skip work it would only do to
    // then find nothing to protect.
    bool Any() const { return m_any.load(std::memory_order_relaxed); }

private:
    ItemExclusions() = default;
    ~ItemExclusions() = default;
    ItemExclusions(const ItemExclusions&) = delete;
    ItemExclusions& operator=(const ItemExclusions&) = delete;

    // A whole plugin, reduced to the load-order bits its forms carry.
    //
    // Stored as a mask rather than as a name so the test is two integer ops per worn item
    // instead of a plugin lookup. A regular plugin owns the top byte of its FormIDs; a
    // light one owns 0xFE plus bits 12-23. Which of the two a plugin is depends on the
    // runtime as much as on the plugin - see FormKeyUtil - so it is decided once here,
    // at load, and never asked again.
    struct PluginMask
    {
        RE::FormID  mask   = 0;
        RE::FormID  prefix = 0;
        std::string name;
    };

    bool Lookup(RE::FormID formID) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        if (m_formIDs.find(formID) != m_formIDs.end()) return true;

        for (const auto& plugin : m_pluginMasks) {
            if ((formID & plugin.mask) == plugin.prefix) return true;
        }
        return false;
    }

    // The loaded plugin with this filename, matched case-insensitively. Null if the load
    // order has no such plugin.
    static const RE::TESFile* FindLoadedFile(std::string_view fileName);

    // Resolve one plugin filename to the bits its forms carry. False if it is not loaded.
    static bool BuildPluginMask(const std::string& fileName, PluginMask& out);

    // Walk the armour and weapon form arrays looking for these editor IDs.
    //
    // The long way round because there is no reverse lookup to take: Skyrim does not keep
    // editor IDs in memory for armour or weapons, so `GetFormEditorID()` answers only
    // where po3's Tweaks (or another editor ID cache) has put them back. An editor ID that
    // matches nothing is passed over in silence like any other absent entry; the README
    // carries the po3 caveat.
    void ResolveEditorIDs(const std::vector<std::string>& editorIDs);

    mutable std::mutex      m_mutex;
    std::atomic<bool>       m_any{false};
    std::unordered_set<RE::FormID> m_formIDs;
    std::vector<PluginMask> m_pluginMasks;
};
