#pragma once

#include <RE/Skyrim.h>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

// The saved looks of an NPC, and which of them they have on.
//
// A saved outfit is a snapshot: the armour the NPC wore and whether their hands were empty
// at the moment it was taken. It lives in OutfitLockManager's store next to "locked" and
// "default", so it is persisted, migrated and enumerated the way every other stored outfit
// already is. This class adds nothing to the co-save.
//
// An outfit is identified by its name in that store, and the name is the only handle the
// menu ever holds. Outfits the Save button makes are named "slot:<n>" and numbered from
// what is already there; outfits an API caller makes (Interface002::CreateOutfit) carry
// whatever name that caller chose, and are listed here alongside them unless they were
// created hidden. Positions in the row are not identity - a delete moves every plate after
// it - which is why nothing outside this class counts.
//
// Putting an outfit on means making it the locked one (AdoptStoredOutfit), so from then
// on the lock defends it exactly as it defends any look the player puts together. The
// first entry in the row, "NPC Default", is not a snapshot: it is the unlocked state, the
// game dressing the NPC as it always did.
//
// Which outfit is *on* is never stored either. It is read off the lock: an unlocked NPC
// is in NPC Default; a locked NPC whose "locked" set equals a slot is wearing that slot;
// anything else is a look of the player's own that no outfit holds. That is what keeps a
// saved outfit safe from being edited by accident - the menu only writes into a slot while
// its row is open and that slot is the one on the NPC (SyncEdited), and a look the player
// made after closing the row matches nothing.
class OutfitSlotManager
{
public:
    static constexpr const char* kSlotPrefix = "slot:";

    static OutfitSlotManager* GetSingleton()
    {
        static OutfitSlotManager instance;
        return &instance;
    }

    static std::string NameOf(std::uint32_t id);

    // Every saved outfit of this actor, in row order: the Save button's own outfits first,
    // lowest number first, then any the API contributed, by name. Empty for an NPC nobody
    // has saved a look for.
    //
    // `includeHidden` brings in the outfits an API caller asked to be kept out of the row.
    // The menu never passes it; the API does, so that an outfit it hid is still one it can
    // find applied - see Worn.
    std::vector<std::string> List(RE::Actor* actor, bool includeHidden = false) const;

    // The outfit the actor is locked to right now, if the locked look equals one. Nullopt
    // for an unlocked actor (NPC Default) and for a look no outfit holds.
    std::optional<std::string> Worn(RE::Actor* actor, bool includeHidden = false) const;

    // Unlocked: the game dresses them.
    bool IsDefault(RE::Actor* actor) const;

    // Hand the actor back to the game. Drops any undress state first - the look it would
    // re-dress into is gone.
    bool SelectDefault(RE::Actor* actor);

    // Put a saved outfit on and lock the actor to it. Drops any undress state first.
    bool Select(RE::Actor* actor, const std::string& name);

    // Snapshot what the actor has on - the locked set if they are locked, otherwise what
    // they are wearing - into a new outfit, then Select it. Returns its name, or an empty
    // string if there was no actor.
    std::string SaveCurrent(RE::Actor* actor);

    // Delete a saved outfit. If it is the one on the actor, they are put into the outfit
    // before it in the row (else the one after), or back to NPC Default if it was the last.
    // The outfit's items stay in their inventory.
    bool Remove(RE::Actor* actor, const std::string& name);

    // Write the locked look into a saved outfit. The menu calls this after each edit it
    // makes while the outfit row is open and `name` is the outfit on the actor; nothing
    // else does.
    void SyncEdited(RE::Actor* actor, const std::string& name);

    // A piece to draw on the outfit's plate: the body piece if the outfit has one, else the
    // head, then the other armour slots, then whatever is left. Null for an empty outfit.
    RE::TESObjectARMO* Representative(RE::Actor* actor, const std::string& name) const;

    // The same, for a whole row at once, and the version the menu uses. Picking each plate
    // in isolation gave outfits that share a cuirass the same picture; this one keeps a
    // plate off a mesh an earlier plate already took whenever the outfit has an
    // alternative. Index-aligned with `names`; a null entry is an empty outfit.
    std::vector<RE::TESObjectARMO*> Representatives(RE::Actor* actor,
        const std::vector<std::string>& names) const;

private:
    OutfitSlotManager() = default;
    ~OutfitSlotManager() = default;
    OutfitSlotManager(const OutfitSlotManager&) = delete;
    OutfitSlotManager& operator=(const OutfitSlotManager&) = delete;

    // Every armour in a stored outfit that still resolves.
    std::vector<RE::TESObjectARMO*> Pieces(RE::Actor* actor, const std::string& name) const;

    // The number in a "slot:<n>" name, or nullopt for a name the Save button did not make.
    static std::optional<std::uint32_t> SlotNumber(const std::string& name);

    // The most telling piece of `pieces` whose mesh is not in `avoid` (lowercased model
    // paths). Null when every piece is spoken for.
    static RE::TESObjectARMO* PickPiece(const std::vector<RE::TESObjectARMO*>& pieces,
        const std::unordered_set<std::string>& avoid);

    // The weapon half of putting an outfit on: empty the actor's hands and keep them empty,
    // or stop caring what they hold.
    void ApplyHands(RE::Actor* actor, bool noWeapon) const;

    // The weapon half of a snapshot: are they meant to be empty-handed?
    static bool HandsEmpty(RE::Actor* actor);
};
