#include "OutfitSlotManager.h"
#include "OutfitLockManager.h"
#include "UndressManager.h"
#include "WeaponLockManager.h"
#include "ItemEquipHelper.h"
#include "FormKeyUtil.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <spdlog/spdlog.h>

namespace
{
    // Sorted, so two stored outfits can be compared as sets.
    std::vector<std::string> SortedKeys(RE::Actor* actor, const std::string& outfitName)
    {
        auto keys = OutfitLockManager::GetSingleton()->GetOutfitItemFormKeys(actor, outfitName);
        std::sort(keys.begin(), keys.end());
        return keys;
    }
}

std::string OutfitSlotManager::NameOf(std::uint32_t id)
{
    return std::string(kSlotPrefix) + std::to_string(id);
}

std::optional<std::uint32_t> OutfitSlotManager::SlotNumber(const std::string& name)
{
    const std::string_view prefix = kSlotPrefix;
    if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0) {
        return std::nullopt;
    }

    std::uint32_t id = 0;
    const char* first = name.data() + prefix.size();
    const char* last = name.data() + name.size();
    const auto parsed = std::from_chars(first, last, id);
    if (parsed.ec != std::errc{} || parsed.ptr != last) {
        return std::nullopt;
    }
    return id;
}

std::vector<std::string> OutfitSlotManager::List(RE::Actor* actor, bool includeHidden) const
{
    std::vector<std::string> names;
    if (!actor) return names;

    auto* lockMgr = OutfitLockManager::GetSingleton();
    for (auto& name : lockMgr->EnumerateOutfitNames(actor)) {
        // "locked" and "default" are the manager's own; they are not looks the player saved
        // and never had a plate.
        if (OutfitLockManager::IsReservedOutfitName(name)) continue;
        if (!includeHidden && lockMgr->GetOutfitHiddenFromUI(actor, name)) continue;
        names.push_back(std::move(name));
    }

    // The store is a hash map, so an order has to be imposed or the row would shuffle
    // between openings. The Save button's outfits keep their numbering and stay in front;
    // anything the API named sorts after them, alphabetically, so a caller that adds one
    // does not push the player's own row around.
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
        const auto na = SlotNumber(a);
        const auto nb = SlotNumber(b);
        if (na && nb) return *na < *nb;
        if (na.has_value() != nb.has_value()) return na.has_value();  // numbered ones first
        return a < b;
    });
    return names;
}

std::optional<std::string> OutfitSlotManager::Worn(RE::Actor* actor, bool includeHidden) const
{
    auto* lockMgr = OutfitLockManager::GetSingleton();
    if (!actor || !lockMgr->IsLocked(actor)) {
        return std::nullopt;
    }

    const auto locked = SortedKeys(actor, "locked");
    const bool handsEmpty = WeaponLockManager::GetSingleton()->IsEnforcing(actor);

    // Two identical snapshots: the first in row order wins. Nothing distinguishes them anyway.
    for (const auto& name : List(actor, includeHidden)) {
        if (lockMgr->GetOutfitNoWeapon(actor, name) != handsEmpty) continue;
        if (SortedKeys(actor, name) == locked) {
            return name;
        }
    }
    return std::nullopt;
}

bool OutfitSlotManager::IsDefault(RE::Actor* actor) const
{
    return actor && !OutfitLockManager::GetSingleton()->IsLocked(actor);
}

bool OutfitSlotManager::SelectDefault(RE::Actor* actor)
{
    if (!actor) return false;

    spdlog::info("OutfitSlotManager::SelectDefault - '{}' goes back to the game's outfit",
        actor->GetName());

    // The look an undress would re-dress into is about to be replaced; the button goes back
    // to "Undress" with it.
    UndressManager::GetSingleton()->ClearUndressState(actor);

    // Unlock also releases the weapon lock, so the hands half needs nothing here.
    return OutfitLockManager::GetSingleton()->Unlock(actor);
}

bool OutfitSlotManager::Select(RE::Actor* actor, const std::string& name)
{
    if (!actor) return false;

    auto* lockMgr = OutfitLockManager::GetSingleton();
    if (OutfitLockManager::IsReservedOutfitName(name) || !lockMgr->HasOutfit(actor, name)) {
        spdlog::warn("OutfitSlotManager::Select - '{}' has no outfit '{}'", actor->GetName(), name);
        return false;
    }

    spdlog::info("OutfitSlotManager::Select - Putting outfit '{}' on '{}'", name, actor->GetName());

    UndressManager::GetSingleton()->ClearUndressState(actor);

    if (!lockMgr->AdoptStoredOutfit(actor, name)) {
        return false;
    }

    ApplyHands(actor, lockMgr->GetOutfitNoWeapon(actor, name));
    return true;
}

std::string OutfitSlotManager::SaveCurrent(RE::Actor* actor)
{
    if (!actor) return {};

    auto* lockMgr = OutfitLockManager::GetSingleton();

    // Numbered past everything the Save button has ever made for this actor, hidden API
    // outfits included - the number is only a name, and reusing one would overwrite.
    std::uint32_t id = 0;
    for (const auto& existing : List(actor, /*includeHidden=*/true)) {
        if (const auto number = SlotNumber(existing)) {
            id = (std::max)(id, *number + 1);
        }
    }
    const std::string name = NameOf(id);

    // The locked set is the look we are defending - what the player put together, minus
    // anything another mod slipped on while the lock was backed off. Only an unlocked NPC
    // is snapshotted off their body, and for them what they wear *is* the look.
    if (lockMgr->IsLocked(actor)) {
        lockMgr->CopyOutfit(actor, "locked", name);
    } else {
        lockMgr->SaveOutfit(actor, name);
    }
    lockMgr->SetOutfitNoWeapon(actor, name, HandsEmpty(actor));

    spdlog::info("OutfitSlotManager::SaveCurrent - Saved '{}' as outfit '{}' ({} item(s), noWeapon={})",
        actor->GetName(), name, lockMgr->GetOutfitItemFormKeys(actor, name).size(),
        lockMgr->GetOutfitNoWeapon(actor, name));

    // On, and locked to it. For an already-locked NPC this moves nothing - the set is the
    // one they wear - but it is what makes the new outfit the one being edited.
    Select(actor, name);
    return name;
}

bool OutfitSlotManager::Remove(RE::Actor* actor, const std::string& name)
{
    if (!actor || OutfitLockManager::IsReservedOutfitName(name)) return false;

    auto* lockMgr = OutfitLockManager::GetSingleton();
    if (!lockMgr->HasOutfit(actor, name)) {
        return false;
    }

    // Hidden ones included: an API caller can delete an outfit it hid, and if that outfit
    // is the one on the actor they still have to be moved off it first.
    const bool hidden = lockMgr->GetOutfitHiddenFromUI(actor, name);
    if (Worn(actor, hidden) == name) {
        // Off the body first, and into another saved look if there is one - the one before
        // it in the row, else the one after. Only the last outfit hands them back to the
        // game. Either way the deleted outfit's pieces stay in the inventory.
        //
        // A hidden outfit has no neighbours - it was never in the row - so deleting the one
        // an API caller had put on hands the actor back to the game, the same answer as
        // deleting the last outfit there is.
        const auto row = hidden ? std::vector<std::string>{} : List(actor);
        std::optional<std::string> next;
        for (size_t i = 0; i < row.size(); ++i) {
            if (row[i] != name) continue;
            if (i > 0) {
                next = row[i - 1];
            } else if (i + 1 < row.size()) {
                next = row[i + 1];
            }
            break;
        }

        if (next) {
            Select(actor, *next);
        } else {
            SelectDefault(actor);
        }
    }

    spdlog::info("OutfitSlotManager::Remove - Deleting outfit '{}' of '{}'", name, actor->GetName());
    return lockMgr->DeleteOutfit(actor, name);
}

void OutfitSlotManager::SyncEdited(RE::Actor* actor, const std::string& name)
{
    if (!actor || OutfitLockManager::IsReservedOutfitName(name)) return;

    auto* lockMgr = OutfitLockManager::GetSingleton();
    if (!lockMgr->HasOutfit(actor, name)) {
        return;
    }

    // Nothing to write into it from an unlocked actor: an edit locks them, so this only
    // happens when the edit was undone by an unlock in between.
    if (!lockMgr->IsLocked(actor)) {
        return;
    }

    lockMgr->CopyOutfit(actor, "locked", name);
    // The menu's weapon clicks switch enforcement on and off as they go (see
    // NoteMenuWeaponChange), so this is the intent of the click, not the state of the
    // hands a frame later.
    lockMgr->SetOutfitNoWeapon(actor, name, WeaponLockManager::GetSingleton()->IsEnforcing(actor));

    spdlog::debug("OutfitSlotManager::SyncEdited - Outfit '{}' of '{}' now holds {} item(s), noWeapon={}",
        name, actor->GetName(), lockMgr->GetOutfitItemFormKeys(actor, name).size(),
        lockMgr->GetOutfitNoWeapon(actor, name));
}

std::vector<RE::TESObjectARMO*> OutfitSlotManager::Pieces(RE::Actor* actor, const std::string& name) const
{
    std::vector<RE::TESObjectARMO*> pieces;
    if (!actor) return pieces;

    for (const auto& key : OutfitLockManager::GetSingleton()->GetOutfitItemFormKeys(actor, name)) {
        auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(
            Persistence::FormKeyUtil::ResolveToRuntimeFormID(key));
        if (armor) pieces.push_back(armor);
    }
    return pieces;
}

RE::TESObjectARMO* OutfitSlotManager::PickPiece(const std::vector<RE::TESObjectARMO*>& pieces,
    const std::unordered_set<std::string>& avoid)
{
    // The piece that says most about the look first: the body, then the head, then the
    // rest of the armour slots, then whatever is left - an amulet says little.
    using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
    static constexpr Slot kPreferred[] = {
        Slot::kBody, Slot::kHead, Slot::kHair, Slot::kFeet, Slot::kHands, Slot::kCalves,
        Slot::kForearms, Slot::kShield, Slot::kTail, Slot::kCirclet,
    };

    const auto usable = [&avoid](RE::TESObjectARMO* armor) {
        if (avoid.empty()) return true;
        std::string path = ItemEquipHelper::GetModelPath(armor);
        std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return path.empty() || avoid.find(path) == avoid.end();
    };

    for (const Slot slot : kPreferred) {
        for (auto* armor : pieces) {
            if ((static_cast<std::uint32_t>(armor->GetSlotMask().get()) &
                 static_cast<std::uint32_t>(slot)) != 0 && usable(armor)) {
                return armor;
            }
        }
    }

    for (auto* armor : pieces) {
        if (usable(armor)) return armor;
    }
    return nullptr;
}

RE::TESObjectARMO* OutfitSlotManager::Representative(RE::Actor* actor, const std::string& name) const
{
    return PickPiece(Pieces(actor, name), {});
}

std::vector<RE::TESObjectARMO*> OutfitSlotManager::Representatives(
    RE::Actor* actor, const std::vector<std::string>& names) const
{
    std::vector<RE::TESObjectARMO*> result(names.size(), nullptr);

    // A plate shows one piece, and outfits built out of one wardrobe share pieces: three
    // looks that all keep the same cuirass and change what is under it came out as the
    // same picture three times, which told the player nothing. So the row is picked as a
    // row - each plate prefers a mesh no plate to its left is already showing, and only
    // falls back to its own best piece when the outfit really has nothing of its own.
    std::unordered_set<std::string> taken;

    for (size_t i = 0; i < names.size(); ++i) {
        const auto pieces = Pieces(actor, names[i]);
        if (pieces.empty()) continue;

        result[i] = PickPiece(pieces, taken);
        if (!result[i]) result[i] = PickPiece(pieces, {});
        if (!result[i]) continue;

        std::string path = ItemEquipHelper::GetModelPath(result[i]);
        std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (!path.empty()) taken.insert(std::move(path));
    }

    return result;
}

void OutfitSlotManager::ApplyHands(RE::Actor* actor, bool noWeapon) const
{
    auto* weaponLock = WeaponLockManager::GetSingleton();

    if (!noWeapon) {
        // Whatever they hold, or pick up, is theirs. We do not hand a weapon back: an
        // outfit does not remember which one, and the NPC's own AI re-arms them from their
        // inventory when it wants to.
        weaponLock->StopEnforcing(actor);
        return;
    }

    // Same as the player taking the last weapon off in the wheel: off now, and kept off.
    for (auto* weapon : ItemEquipHelper::GetEquippedWeapons(actor)) {
        if (weapon && weapon->GetWeaponType() != RE::WEAPON_TYPE::kHandToHandMelee) {
            ItemEquipHelper::UnequipItem(actor, weapon);
        }
    }
    weaponLock->Enforce(actor);
}

bool OutfitSlotManager::HandsEmpty(RE::Actor* actor)
{
    // Either we are already keeping them empty, or they simply are.
    return WeaponLockManager::GetSingleton()->IsEnforcing(actor) ||
           !WeaponLockManager::HoldsWeapon(actor);
}
