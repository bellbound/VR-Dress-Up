#pragma once

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <cstdint>
#include "FormKeyUtil.h"

// Stores a single armor item in a load-order-independent way
// Uses FormKey format: "0x[LocalFormID]~[PluginName]"
struct SavedArmorItem
{
    std::string formKey;  // e.g., "0x10C0E3~Skyrim.esm"

    // Returns true if this item is valid and can be equipped
    bool IsValid() const {
        if (formKey.empty()) return false;
        RE::FormID runtimeId = Persistence::FormKeyUtil::ResolveToRuntimeFormID(formKey);
        return runtimeId != 0 && RE::TESForm::LookupByID<RE::TESObjectARMO>(runtimeId) != nullptr;
    }

    RE::TESObjectARMO* GetArmor() const {
        if (formKey.empty()) return nullptr;
        RE::FormID runtimeId = Persistence::FormKeyUtil::ResolveToRuntimeFormID(formKey);
        return RE::TESForm::LookupByID<RE::TESObjectARMO>(runtimeId);
    }
};

// Stores an outfit (collection of armor items)
struct SavedOutfit
{
    std::vector<SavedArmorItem> items;

    // FormKey of the actor this outfit belongs to, e.g. "0x13BBF~Skyrim.esm".
    //
    // Stored alongside OutfitKey::actorRefID from serialization v5 onwards. The
    // in-memory key stays the runtime ref ID (so nothing else has to change), but
    // the *persisted* identity is now load-order independent: a runtime ref ID is
    // only meaningful within the load order that produced it, so an outfit saved
    // under one load order used to attach to a different NPC - or to nobody - after
    // a plugin was added or removed.
    //
    // Empty for records loaded from v4 or earlier, and for dynamic actors.
    std::string actorFormKey;

    // Whether this look has the NPC empty-handed. An outfit says nothing about *which*
    // weapon an NPC carries - that is theirs to choose - only whether they carry one, the
    // same distinction WeaponLockManager draws. Only the saved outfit slots set it; for
    // "locked" the live answer is WeaponLockManager::IsEnforcing. Stored from v6.
    bool noWeapon = false;

    // Keep this outfit out of the wheel's outfit row. A property of the *name*, not of the
    // contents: copying one outfit over another leaves the destination's flag alone, or a
    // SyncEdited from "locked" would drag the source's visibility along with the items.
    //
    // Only ever set by API callers (Interface002::CreateOutfit) that keep an outfit for
    // their own use and do not want the player switching to it by hand. Outfits the player
    // saved are visible, and so is anything loaded from a pre-v7 co-save. Stored from v7.
    bool hiddenFromUI = false;
};

// Key for outfit storage: actor ref ID + outfit name
struct OutfitKey
{
    RE::FormID actorRefID = 0;
    std::string outfitName;

    bool operator==(const OutfitKey& other) const
    {
        return actorRefID == other.actorRefID && outfitName == other.outfitName;
    }
};

// Hash function for OutfitKey
struct OutfitKeyHash
{
    std::size_t operator()(const OutfitKey& key) const
    {
        return std::hash<RE::FormID>()(key.actorRefID) ^
               (std::hash<std::string>()(key.outfitName) << 1);
    }
};

class OutfitLockManager : public RE::BSTEventSink<RE::TESEquipEvent>,
                          public RE::BSTEventSink<RE::TESActorLocationChangeEvent>,
                          public RE::BSTEventSink<RE::TESObjectLoadedEvent>
{
public:
    // v4: FormKey strings for armor items
    // v5: + actorFormKey per outfit, so the *actor* identity is load-order
    //     independent too. v4 records still load; they simply have no actorFormKey.
    // v6: + noWeapon per outfit. v5 records load with it unset.
    // v7: + hiddenFromUI per outfit. v6 records load with it unset, i.e. every outfit
    //     already in a save stays visible in the row - which is what it was.
    static constexpr std::uint32_t kSerializationVersion = 7;
    static constexpr std::uint32_t kMinReadableVersion = 4;
    static constexpr std::uint32_t kOutfitRecord = '5OLF';  // 5 + OutfitLock outFit
    static constexpr std::uint32_t kPlayerItemsRecord = '5OPI';  // 5 + OutfitLock Player Items

    static OutfitLockManager* GetSingleton()
    {
        static OutfitLockManager instance;
        return &instance;
    }

    // Register for equip events
    void Initialize();

    // BSTEventSink<TESEquipEvent> interface
    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESEquipEvent* a_event,
        RE::BSTEventSource<RE::TESEquipEvent>* a_eventSource) override;

    // BSTEventSink<TESActorLocationChangeEvent> interface
    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESActorLocationChangeEvent* a_event,
        RE::BSTEventSource<RE::TESActorLocationChangeEvent>* a_eventSource) override;

    // BSTEventSink<TESObjectLoadedEvent> interface: checks a locked NPC whose body appears
    // after the player's own arrival, e.g. a follower another mod brings along later
    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESObjectLoadedEvent* a_event,
        RE::BSTEventSource<RE::TESObjectLoadedEvent>* a_eventSource) override;

    // === Outfit Management ===

    // Save current equipped armor as an outfit for the given actor
    bool SaveOutfit(RE::Actor* actor, const std::string& outfitName);

    // Apply a saved outfit to an actor
    // If unequipOthers is true, unequips armor in slots 30-45 first
    // Returns true on success, false if outfit not found or actor invalid
    bool ApplyOutfit(RE::Actor* actor, const std::string& outfitName, bool unequipOthers = false);

    // Delete a saved outfit
    bool DeleteOutfit(RE::Actor* actor, const std::string& outfitName);

    // Check if an actor has a saved outfit with the given name
    bool HasOutfit(RE::Actor* actor, const std::string& outfitName) const;

    // Copy one stored outfit over another (or into a new name), items and flags alike.
    // Map only - equips nothing. Returns false if there is no source outfit.
    bool CopyOutfit(RE::Actor* actor, const std::string& from, const std::string& to);

    // The empty-hands flag of a stored outfit; false when there is no such outfit.
    bool GetOutfitNoWeapon(RE::Actor* actor, const std::string& outfitName) const;
    void SetOutfitNoWeapon(RE::Actor* actor, const std::string& outfitName, bool noWeapon);

    // Names the wardrobe keeps for itself: "locked" is the look being defended, "default"
    // is what the actor wore before anyone touched them, "preundress" is what a Re-dress
    // puts back (UndressManager) and "undo" is the scratch a history restore goes through
    // (DressHistory). None is a saved outfit, none appears in the row, and an API caller
    // must not be able to create, overwrite or delete one by name.
    //
    // The last two were missing here, and both are reachable state: an undress survives a
    // save, so a player who undressed an NPC and reloaded found "preundress" sitting in
    // their outfit row as a plate they could select, overwrite or delete - which is the
    // look a Re-dress was going to put back.
    static bool IsReservedOutfitName(const std::string& outfitName);

    // Create an empty outfit under `outfitName`. Equips nothing and takes no snapshot -
    // the caller fills it with SetOutfitFromFormIDs / SetOutfitFromFormKeys.
    //
    // False if the name is reserved, empty, or already taken: creating over an existing
    // outfit would silently throw its contents away.
    bool CreateOutfit(RE::Actor* actor, const std::string& outfitName, bool hiddenFromUI);

    // Whether a stored outfit is kept out of the wheel's row. False when there is no such
    // outfit.
    bool GetOutfitHiddenFromUI(RE::Actor* actor, const std::string& outfitName) const;
    void SetOutfitHiddenFromUI(RE::Actor* actor, const std::string& outfitName, bool hidden);

    // Lock an actor (creates "locked" outfit from current equipped armor).
    //
    // Snapshots what the actor has on right now, which is what every caller wants: they
    // have just changed the outfit and are locking the result.
    bool Lock(RE::Actor* actor);

    // Make a stored outfit the locked one and put it on: `sourceName` is copied over
    // "locked", applied with everything else taken off, and defended from then on. The
    // stored outfit itself is left alone. Returns false if there is no such outfit.
    //
    // This is how the outfit slots switch an NPC between saved looks. It goes on
    // regardless of what the NPC has been dressed in since - same bracket as a menu edit,
    // so the watcher does not read our own equips as somebody else undressing them.
    bool AdoptStoredOutfit(RE::Actor* actor, const std::string& sourceName);

    // Unlock an actor: drop the "locked" outfit, hand their original one back and stop
    // defending them.
    bool Unlock(RE::Actor* actor);

    // Stop defending the actor while leaving them dressed exactly as they are.
    //
    // Unlock's whole job is to give the NPC back to the game, and both halves of that
    // change what they wear: the kept "default" goes back on, and restoring their original
    // outfit record asks the engine to re-dress them. A caller that has just put an NPC
    // into a look and wants it to *stay* wants neither.
    //
    // So this drops the lock, the SeverActions take-over and the weapon lock, and stops
    // there. Two things are deliberately left in place:
    //
    //   - The stored "default". The actor's own look is the one piece of information that
    //     cannot be recovered once it is gone, and a later Unlock is still owed it.
    //   - The assigned outfit record. It is what holds the look through a cell reset now
    //     that nothing of ours is watching, and blanking it would strip the NPC. The pool
    //     slot stays taken until somebody calls Unlock, which is the full hand-back.
    bool UnlockKeepingEquipment(RE::Actor* actor);

    // Check if an actor is locked
    bool IsLocked(RE::Actor* actor) const;

    // Push the actor's "locked" outfit into a real Outfit form and assign it, which is
    // what makes SPID suspend distribution for them. Safe to call repeatedly: it
    // no-ops when neither the item set nor the assigned outfit has changed.
    void PromoteLockToOutfitForm(RE::Actor* actor);

    // === Player Item Tracking ===

    // Mark an item as given from player to this actor
    void MarkItemAsPlayerGiven(RE::Actor* actor, RE::FormID itemID);

    // Check if actor has any items from player (in their inventory)
    bool HasPlayerItems(RE::Actor* actor) const;

    // Return all player-originated items back to player's inventory
    void ReturnPlayerItems(RE::Actor* actor);

    // === Gallery Item Tracking (Session-based, not persisted) ===

    // Mark an item as spawned from gallery for this actor (should be destroyed on unequip)
    void MarkItemAsGallerySpawned(RE::Actor* actor, RE::FormID itemID);

    // Check if an item was spawned from gallery
    bool IsGallerySpawnedItem(RE::Actor* actor, RE::FormID itemID) const;

    // Unmark a gallery item (called after destruction)
    void UnmarkGalleryItem(RE::Actor* actor, RE::FormID itemID);

    // Drop every gallery mark this actor is carrying, making the pieces ordinary
    // inventory. Pass null to release every actor. `reason` goes in the log.
    //
    // The mark means "the player is trying this on; bin it when they take it off again",
    // and that is only true for as long as the wheel keeps showing the gallery view they
    // picked it from. It used to outlive the menu entirely, and a piece the player had
    // settled on hours earlier was still armed: Vendressa's Wayward Knight Set Top was
    // marked at 20:27:00, kept through the close at 20:45:12, and then deleted out of her
    // inventory at 20:53:44 by the undress button in a completely different menu session -
    // with the redress that was meant to put it back already holding a reference to an item
    // that no longer existed.
    //
    // The other direction was wrong for longer. Closing the wheel was the only thing that
    // released, so a try-on stayed disposable through an outfit save, through backing out
    // of the category, through the whole rest of the session - and taking it off an hour
    // of browsing later destroyed a piece the player had long since chosen, out of a saved
    // outfit that still named it. Everything that moves the wheel off the gallery releases
    // now; see DressupMenuManager::SettleGalleryTryOns for the list.
    void ReleaseGalleryItems(RE::Actor* actor, const char* reason = "the wheel moved on");

    // === Default Outfit (Vanilla Restore) ===
    //
    // What an NPC wore before the player ever touched them, kept under "default" from the
    // first edit until the lock is released. Unlock puts it back on before handing the NPC
    // to the game: the engine only re-dresses some actors on its own when their outfit is
    // restored - the rest stayed in whatever the player had left them in.

    // Snapshot what an unlocked actor has on as their "default", if none is kept yet.
    // No-op for a locked actor (their default was taken when they were first locked), for
    // the player, and when one is already stored. Called at the start of every edit that
    // can lock an actor, before anything comes off.
    void RememberDefaultIfUnlocked(RE::Actor* actor);

    // Check if actor has a saved default (vanilla) outfit
    bool HasDefaultOutfit(RE::Actor* actor) const;

    // Restore actor to their default outfit and delete the saved default
    // Returns true if restored, false if no default exists
    bool RestoreAndClearDefault(RE::Actor* actor);

    // === Serialization ===

    // Called by SKSE on game save
    static void OnGameSave(SKSE::SerializationInterface* a_intfc);

    // Called by SKSE on game load (standalone — includes its own while loop)
    static void OnGameLoad(SKSE::SerializationInterface* a_intfc);

    // Clear state before loading records (called once by central dispatch)
    static void OnPreLoad();

    // Process a single serialization record (called by central dispatch loop)
    static void OnLoadRecord(SKSE::SerializationInterface* a_intfc,
        std::uint32_t type, std::uint32_t version, std::uint32_t length);

    // Called by SKSE on game revert (new game or load)
    static void OnRevert(SKSE::SerializationInterface* a_intfc);

    // === Cell Change Handling ===

    // Called on post load game to scan for locked NPCs in current cell
    void OnPostLoadGame();

    // Apply locked outfits to NPCs in the given location (or current cell if null)
    void ApplyLockedOutfitsInLocation(RE::BGSLocation* location = nullptr);

    // === Interface002 support: enumeration and FormKey injection ===
    //
    // These exist so an outfit set can be read out of one savegame and written into
    // another without either side handling runtime form IDs.

    // Names of every outfit stored for this actor, including "locked" and "default".
    std::vector<std::string> EnumerateOutfitNames(RE::Actor* actor) const;

    // FormKeys of the armour in one stored outfit, in stored order.
    std::vector<std::string> GetOutfitItemFormKeys(RE::Actor* actor,
                                                  const std::string& outfitName) const;

    // FormKeys of the items this actor was given by the player.
    std::vector<std::string> GetPlayerGivenFormKeys(RE::Actor* actor) const;

    // Replace (or create) an outfit from FormKeys. Map only - equips nothing and
    // does not touch inventory. Returns the number of keys accepted.
    //
    // An outfit that already exists keeps its own noWeapon and hiddenFromUI: those belong
    // to the name, and this call is about the contents.
    uint32_t SetOutfitFromFormKeys(RE::Actor* actor, const std::string& outfitName,
                                   const std::vector<std::string>& formKeys);

    // The same, from runtime FormIDs - what a caller holding RE::TESObjectARMO* actually
    // has. They are converted to FormKeys before storage, so what is persisted stays
    // load-order independent either way. Returns the number accepted.
    uint32_t SetOutfitFromFormIDs(RE::Actor* actor, const std::string& outfitName,
                                  const std::vector<RE::FormID>& formIDs);

    // Re-register player-given items from FormKeys. Returns the number accepted.
    uint32_t MarkPlayerGivenFromFormKeys(RE::Actor* actor,
                                         const std::vector<std::string>& formKeys);

    // === User-edit bracket ===
    //
    // Held for the duration of a menu-driven outfit change. The external-change watcher
    // ignores equip traffic while one is open, because the change is ours and the lock is
    // about to be re-saved to match it - see ScopedLockSuspension.
    void BeginUserEdit();
    void EndUserEdit(RE::FormID actorID = 0);

    // Is this actor's gear moving because the player is editing it?
    //
    // Not the same question as "is a bracket open", and asking it that way was wrong. The
    // engine does not report an equip inside the call that caused it: an ordinary unequip
    // comes back 17-30ms later, and a Devious Devices removal - a zadlibs.UnlockDevice
    // dispatched into the Papyrus VM - the best part of a second. The bracket around the
    // click has closed by then, so every one of those events read as somebody else moving
    // the actor. Two things went wrong on the back of that, both in DressUpVR.log
    // 2026-08-26: gallery try-ons survived being taken off in the menu ("Keeping
    // gallery-spawned item 'Elegant Riding Attire' ... something else undressed them", 20ms
    // after the click that displaced it), and the watcher below fought the player's own
    // edits - a reapply queued at 20:58:19.083 and an OUTFIT TUG-OF-WAR warning 1.7s later
    // on an NPC nobody but the menu had touched.
    //
    // So the bracket keeps echoing for a moment after it closes, for the one actor it was
    // opened on. A closed bracket on a different actor is somebody else's doing as before.
    bool IsUserEdit(RE::FormID actorID) const;

    // Add any item of a stored outfit that the actor does not already have.
    // Returns the number added.
    //
    // MUST be called before applying a freshly injected outfit: ApplyOutfit prunes
    // items the actor does not have, and that pruning rewrites the stored map - so
    // applying against an empty inventory destroys the outfit rather than just
    // failing to dress the actor.
    uint32_t EnsureOutfitItemsInInventory(RE::Actor* actor, const std::string& outfitName);

    // === Menu-edit reconciliation ===
    //
    // A menu edit used to end by snapshotting everything the actor had on and calling
    // that the locked outfit. That is only true if what they had on was ours to begin
    // with. It often is not: while the reapply throttle has us slowed down, or inside the
    // reapply delay, a locked NPC can be wearing gear some other mod put there - and one
    // click then wrote that gear into the lock permanently. The pair below replaces the
    // snapshot with a delta, and gives the player a clean actor to edit in the first
    // place.

    // FormIDs of the armour the actor is wearing right now, sorted and de-duplicated.
    // Same view of "worn" as SaveOutfit uses, queued equips and all.
    std::vector<RE::FormID> SnapshotWornArmor(RE::Actor* actor) const;

    // Put a locked actor back into their locked outfit before the player starts editing
    // it, so they are not dressing somebody else's gear. Drops any reapply throttle first:
    // the player has walked up and opened the wheel on this actor, which is worth one
    // reapply even mid-fight. No-op when they are already wearing the locked set.
    void ReconcileBeforeUserEdit(RE::Actor* actor);

    // Fold one menu edit into the stored "locked" outfit, as the difference between what
    // the actor wore when the edit began and what they wear now. Anything worn on both
    // sides is left exactly as the stored outfit already had it, so gear the edit did not
    // touch can neither enter nor leave the lock. Returns false if the actor is no longer
    // locked.
    bool UpdateLockedOutfitFromEdit(RE::Actor* actor, const std::vector<RE::FormID>& wornBefore);

private:
    OutfitLockManager() = default;
    ~OutfitLockManager() = default;
    OutfitLockManager(const OutfitLockManager&) = delete;
    OutfitLockManager& operator=(const OutfitLockManager&) = delete;

    // Get all currently equipped armor on an actor
    std::vector<RE::TESObjectARMO*> GetEquippedArmor(RE::Actor* actor) const;

    // Unequip every worn armour piece that is not in `keep`. Passing an empty `keep`
    // strips the actor, which is what the old UnequipArmorSlots did unconditionally.
    void UnequipArmorExcept(RE::Actor* actor, const std::vector<RE::TESObjectARMO*>& keep);

    // Equip a list of armor items on an actor
    void EquipArmorList(RE::Actor* actor, const std::vector<RE::TESObjectARMO*>& items);

    // Get mod name for a form (for logging)
    std::string GetModName(RE::TESForm* form) const;

    // === Re-entrancy ===
    //
    // Our own UnequipObject/EquipObject calls come straight back to us as TESEquipEvents.
    // OutfitFormBackend::IsApplying only covers the SetOutfit path (it is a time window
    // opened in DispatchSetOutfit), so ApplyOutfit's direct equip-manager calls used to
    // re-enter ProcessEvent - and a gallery-marked piece would be destroyed by the very
    // apply that was putting it back on.
    void BeginSelfDriven(RE::FormID actorID);
    void EndSelfDriven(RE::FormID actorID);
    bool IsSelfDriven(RE::FormID actorID) const;

    // RAII bracket for anything that drives equips on one actor.
    class SelfDrivenScope
    {
    public:
        SelfDrivenScope(OutfitLockManager* mgr, RE::FormID actorID)
            : m_mgr(mgr), m_actorID(actorID)
        {
            if (m_mgr && m_actorID) m_mgr->BeginSelfDriven(m_actorID);
        }
        ~SelfDrivenScope()
        {
            if (m_mgr && m_actorID) m_mgr->EndSelfDriven(m_actorID);
        }
        SelfDrivenScope(const SelfDrivenScope&) = delete;
        SelfDrivenScope& operator=(const SelfDrivenScope&) = delete;

    private:
        OutfitLockManager* m_mgr;
        RE::FormID m_actorID;
    };

    // How long a reconcile stands as done. Equips are queued, so the actor still looks
    // wrong for a frame or two after one; without this a second menu open in that window
    // would fire another full reapply.
    static constexpr std::int64_t kUserEditReconcileDebounceMs = 1000;

    // Coalesce location-change reapplies. Door transitions and fast travel fire these in
    // bursts, and a full reapply per burst is what turns 2 followers into 24 equip events.
    static constexpr std::int64_t kLocationDebounceMs = 1500;

    // === External-change enforcement (bReapplyOnExternalChange) ===
    //
    // A lock only survived a location change or a save before this: anything that undressed
    // a locked NPC in place - a scene, a bath mod, an outfit manager we did not detect -
    // stayed undressed until the player walked them through a door.
    //
    // The delay coalesces a burst (one outfit swap is a dozen equip events) into a single
    // reapply. The throttle below then caps the *sustained* rate, because the other half of
    // the problem is a mod that undresses the NPC as fast as we redress them: every one of
    // those exchanges runs XPMSE/DD/OBody Papyrus for both mods, and the suspended stack
    // count climbs until the VM tries to freeze itself to dump stacks - a 30s stall each
    // time. We cannot stop the other mod. We can refuse to keep up with it.
    //
    // This was two limiters with two hard stand-downs: a per-event storm breaker (40 equip
    // events in a second, then 30s of silence) and a leaky bucket on our own reapplies (5
    // too close together, then 300s of silence). They measured two symptoms of one fight
    // and both gated the same single action, so one of them was always redundant - and a
    // stand-down is the wrong shape of answer anyway. For as long as it held, the NPC stayed
    // in whatever the other mod had chosen, and we had no idea whether the fight was still
    // going, because we had stopped looking.
    //
    // One limiter now, and it never stops looking. Pressure rises by one per attempt that
    // found the actor genuinely out of their outfit and falls with idle time; the interval
    // between attempts is derived from it, doubling per unit of pressure past
    // iReapplyBurstAllowance up to iReapplyMaxIntervalSec. Under the allowance nothing is
    // throttled at all. At the top we are still redressing the NPC once a minute - often
    // enough that they spend most of their time dressed, rarely enough that the Papyrus cost
    // is noise - and the first attempt that finds them already correct is what tells us the
    // fight is over and lets us speed back up.

    // Something other than us changed a locked actor's armour. Schedules a reapply.
    //
    // `equipped` is the event's own direction. It is not acted on here - one event says
    // nothing about where a burst is going - but it is what the window below is built from.
    void NoteExternalOutfitChange(RE::Actor* actor, RE::FormID baseObject, bool equipped);

    // Put a reapply on the timer, at the coalescing delay or at the far side of the current
    // throttle interval, whichever is later. False if one was already on its way. Nothing
    // here refuses outright: an attempt is deferred, never abandoned, so the one that
    // discovers the fight has ended always eventually happens.
    bool ScheduleReapply(RE::FormID actorID, const char* actorName, const char* reason);

    // Fires on the main thread once that delay is up. Waits again while there is no body to
    // dress, up to kMaxBodyWaits times; after that TESObjectLoadedEvent starts a new check.
    static constexpr int kMaxBodyWaits = 20;
    void RunPendingReapply(RE::FormID actorID, int bodyWaits = 0);

    // Fold one attempt into this actor's pressure and set the earliest the next may run.
    // Charged whether or not the actor had actually diverged: an attempt that found nothing
    // still costs a full inventory walk, and a mod thrashing gear that is not in the outfit
    // would otherwise buy itself one of those per coalescing delay forever.
    void NoteReapplyAttempt(RE::FormID actorID, const char* actorName, bool diverged);

    // How long to wait between attempts at the given pressure.
    std::int64_t ReapplyIntervalMs(double pressure) const;

    // Drop this actor's throttle back to nothing. Returns true if it was slowed. Only the
    // player opening the wheel on the actor calls this: it is a deliberate override of a
    // limiter that exists to keep us out of a fight with another mod, not something to do
    // on a timer.
    bool ResetReapplyThrottle(RE::FormID actorID);

    // Is what the actor is wearing still the locked set? Another mod re-equipping a piece
    // that is already part of the outfit is not a divergence, and must not add pressure -
    // otherwise a mod that merely refreshes gear would slow us down without ever having
    // undressed anyone.
    bool DiffersFromLockedOutfit(RE::Actor* actor) const;

    // The locked outfit as runtime FormIDs, sorted and de-duplicated, filtered exactly the
    // way DiffersFromLockedOutfit filters it: body parts and rendered devices are left out,
    // because TNG and DD put those back regardless and counting them would make every actor
    // look permanently diverged. Empty for an unlocked actor.
    std::vector<RE::FormID> LockedOutfitFormIDs(RE::Actor* actor) const;

    // === Letting an undress through (bAllowUndress) ===
    //
    // The lock above is deliberately blunt: anything that moves a locked NPC's armour gets
    // the outfit put straight back. That is right for a mod quietly re-dressing an NPC and
    // wrong for the mods the player *meant* to undress them - OStim, VR Sex Menu, a bath
    // scene - which now spend the whole scene in a tug-of-war they cannot win.
    //
    // So a change is watched before it is answered. The reapply already coalesces a burst
    // (one outfit swap is a dozen equip events); this stretches that window to
    // iUndressWindowMs and reads the direction of what landed inside it. If the burst only
    // ever took things off, and what is left is a subset of the locked outfit with nothing
    // on the body slot, the undress is accepted rather than fought: the lock narrows to what
    // they are actually wearing and the Undress/Redress button flips to Re-dress, with the
    // look they lost stored as the thing to put back.
    //
    // The direction test is deliberately one-way. An equip of anything the locked outfit
    // does not already hold ends it - an undress followed by another mod's own outfit going
    // on is not an undress, it is a dress, and that is the case the lock exists for. What we
    // will accept afterwards is that same mod putting the NPC's *own* clothes back at the end
    // of the scene, which is the mirror of the rule above and is what returns them to Dressed.

    // What one coalescing window has seen, for the direction test. Lives in ReapplyState and
    // is cleared each time a window opens.
    struct DressWindow
    {
        // Armour equipped during the window, as base object FormIDs. Capped: this is
        // appended to on the game thread, once per equip event on a locked actor.
        std::vector<RE::FormID> equips;

        // More equips than the cap. Never an undress - a burst that big is some other mod
        // dressing the NPC, and we have no idea what half of it was.
        bool equipOverflow = false;

        // Their body only appeared during the window. The engine re-dresses and loses items
        // then, so nothing seen in it is an undress or redress to accept.
        bool arrived = false;
    };

    // How many equips one window keeps before it gives up and calls the burst a dress.
    static constexpr std::size_t kDressWindowMaxEquips = 8;

    void NoteWindowEquip(DressWindow& window, RE::FormID baseObject) const;

    // Read the window and the actor's current gear, and either accept the change - narrowing
    // the lock and moving the undress state to match - or leave it to the reapply. True when
    // it was accepted and nothing should be put back.
    bool TryAcceptExternalDressChange(RE::Actor* actor, const DressWindow& window);

    // Take the pieces `stripped` (locked-outfit FormIDs no longer worn) out of the lock and
    // hand the look they made to UndressManager as the thing a Re-dress puts back.
    void AcceptExternalUndress(RE::Actor* actor, const std::vector<RE::FormID>& lockedBefore);

    struct ReapplyState
    {
        bool pending = false;                // a delayed reapply is already on its way
        std::int64_t nextAttemptMs = 0;      // earliest the next attempt may run
        double pressure = 0.0;               // in reapplies; sets the interval, drains when idle
        std::int64_t reportedIntervalMs = 0; // slowest interval already written to the log
        bool lastAttemptWasted = false;      // the last attempt found nothing to put back
        DressWindow window;                  // what the pending window has seen so far
    };
    std::unordered_map<RE::FormID, ReapplyState> m_reapply;
    mutable std::mutex m_reapplyMutex;

    // Number of stored "locked" outfits. Read on the equip-event path, which runs for every
    // equip in the loaded area, so the no-locked-NPC case costs an atomic load rather than
    // m_mutex on the game thread. Maintained by RefreshLockedCount.
    std::atomic<int> m_lockedCount{0};

    // Recount m_lockedCount from m_outfits. Caller must hold m_mutex.
    void RefreshLockedCount();

    // Menu edits in flight. Their equips are ours, and the lock is re-saved when they end.
    std::atomic<int> m_userEditCount{0};

    // The actor the last bracket was opened on, and when it closed, for IsUserEdit's echo.
    // One pair rather than a map: the menu edits one actor at a time, and the equip sink
    // has to answer this for every equip in the loaded area, so it must not take a lock.
    std::atomic<RE::FormID> m_lastEditActor{0};
    std::atomic<std::int64_t> m_lastEditEndMs{0};

    // How long an equip event may lag the edit that caused it and still count as ours.
    // Measured over a full session: 17-30ms for an engine unequip, 165-174ms when Devious
    // Devices' Papyrus is in the middle. A second is generous against a loaded frame and
    // still narrow enough that a scene undressing a locked NPC is not going to land inside
    // it - and if one does, the worst that follows is one reapply skipped.
    static constexpr std::int64_t kUserEditEchoMs = 1000;

    bool m_initialized = false;
    bool m_cellEventRegistered = false;

    // Outfit storage: key = (actor ref ID, outfit name), value = outfit data
    std::unordered_map<OutfitKey, SavedOutfit, OutfitKeyHash> m_outfits;

    // Player item tracking: actor ref ID -> set of item FormIDs given from player
    std::unordered_map<RE::FormID, std::unordered_set<RE::FormID>> m_playerGivenItems;

    // Gallery item tracking: actor ref ID -> set of item FormIDs spawned from gallery
    // These items are destroyed when unequipped (session-based, not persisted)
    std::unordered_map<RE::FormID, std::unordered_set<RE::FormID>> m_gallerySpawnedItems;

    // Lock-free "is there any gallery item at all" flag. TESEquipEvent lands on the game
    // thread for every equip in the loaded area - hundreds a second once some other mod
    // starts thrashing - and taking m_mutex on each one puts that contention on the frame.
    // Gallery items are rare and short-lived, so this is false almost always.
    std::atomic<bool> m_hasGalleryItems{false};

    // Mutex for thread safety
    mutable std::mutex m_mutex;

    // Actors whose equip events are our own doing. Separate lock: ApplyOutfit holds
    // m_mutex in places and the equip handler must never wait on it.
    std::unordered_set<RE::FormID> m_selfDriven;
    mutable std::mutex m_selfDrivenMutex;
    std::atomic<int> m_selfDrivenCount{0};

    // Last time we reapplied a locked outfit, per actor, for the debounce above.
    std::unordered_map<RE::FormID, std::int64_t> m_lastApplyMs;
    mutable std::mutex m_lastApplyMutex;
};

// RAII helper for outfit modifications on potentially locked actors
// - Tracks whether actor was locked before changes
// - Keeps what an unlocked actor had on as their "default", for the eventual unlock
// - Folds the changes made inside the scope into the locked outfit on exit
// Usage: ScopedLockSuspension suspension(actor);
//        ... make outfit changes ...
//        if (!suspension.WasLocked()) { AutoLockNpc(); }
//
// The exit used to call SaveOutfit, i.e. snapshot everything worn and call that the lock.
// It no longer does. A snapshot cannot tell the piece the player just clicked from a piece
// another mod put on while we were slowed down, and Vendressa's log is what that costs: we
// spent 30s not reapplying to her, the engine re-dressed her out of her own
// inventory, and the next click wrote all seven of those pieces into her locked outfit -
// 7 items in, 12 items out - with no way back. Only what this scope actually changed goes
// in or out now; see UpdateLockedOutfitFromEdit.
class ScopedLockSuspension
{
public:
    explicit ScopedLockSuspension(RE::Actor* actor)
        : m_actor(actor)
        , m_wasLocked(actor ? OutfitLockManager::GetSingleton()->IsLocked(actor) : false)
    {
        auto* mgr = OutfitLockManager::GetSingleton();

        // Opened before the snapshot: whatever we do below is ours, and the watcher must
        // not read it as somebody else undressing the actor.
        mgr->BeginUserEdit();

        if (m_actor && m_wasLocked) {
            m_wornBefore = mgr->SnapshotWornArmor(m_actor);
        } else if (m_actor) {
            // The first edit: this is the last moment their own look is still on them.
            mgr->RememberDefaultIfUnlocked(m_actor);
        }
    }

    ~ScopedLockSuspension()
    {
        if (m_actor && m_wasLocked) {
            auto* mgr = OutfitLockManager::GetSingleton();
            mgr->UpdateLockedOutfitFromEdit(m_actor, m_wornBefore);
            mgr->PromoteLockToOutfitForm(m_actor);
        }

        // Ends last: the update above is what makes the new look the locked one, and the
        // watcher must not see the scope's own equips before that has happened. The actor
        // goes with it so the equips still in flight are recognised as this scope's when
        // the engine gets round to reporting them - see IsUserEdit.
        OutfitLockManager::GetSingleton()->EndUserEdit(m_actor ? m_actor->GetFormID() : 0);
    }

    // Was the actor locked before we started?
    bool WasLocked() const { return m_wasLocked; }

    // Non-copyable
    ScopedLockSuspension(const ScopedLockSuspension&) = delete;
    ScopedLockSuspension& operator=(const ScopedLockSuspension&) = delete;

private:
    RE::Actor* m_actor;
    bool m_wasLocked;

    // What the actor had on when the scope opened. Empty when they were not locked, in
    // which case the exit has nothing to fold into and the caller locks from scratch.
    std::vector<RE::FormID> m_wornBefore;
};
