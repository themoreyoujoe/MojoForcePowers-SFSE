// MojoReanimate - SFSE plugin
//
// Papyrus natives (script Mojo_Native, all global):
//     bool IsAvailable()                   true only when the natives below are safe to use
//     ReviveKeepLook(Actor akActor)        revive without the inventory reset
//     TrimDuplicateGear(Actor akActor)     remove armor/weapons added since the revive
//
// Why ReviveKeepLook: Papyrus Actor.Resurrect() queues a ResurrectFunctor that always
// calls the engine's Actor::Resurrect(resetInventory = true). That reset rebuilds a
// generic NPC from its leveled template, so a corpse comes back with a different face.
// Calling the same virtual (vtable slot 0x139) with false keeps the actor's generated
// look (stored in its own extra data, type 0x2B) and its current gear.
//
// Why TrimDuplicateGear: decompiling Actor::Resurrect showed it only touches the
// inventory when resetInventory is true, yet armor still multiplied with each
// kill-and-revive cycle. The log showed the worn entry's count DOUBLING at each death
// (2 -> 4; the corpse screen shows one less). ReviveKeepLook records a baseline at the
// thrall's first revive, and TrimDuplicateGear removes anything above it. Scripts call
// it after each revive and when the thrall dies, so the corpse never shows the
// doubled count either. Worn entries keep at least one copy, and anything
// accidentally unequipped is put back on.
//
// VERSION GUARD
// Resurrect is reached through a vtable slot. A game update that adds a virtual
// function before it would make slot 0x139 some other function, and calling it would
// crash. So the natives are only registered on game versions in kVerifiedVersions,
// where the slot was checked in the decompiled ResurrectFunctor (it calls +0x9C8).
// On any other version nothing is registered: IsAvailable() then returns false (the
// default for an unbound native) and the Papyrus script falls back to plain
// Resurrect. The same happens when the DLL isn't installed at all.
//
// To verify a new game version: re-decompile ResurrectFunctor_vf01 in the Ghidra
// workspace, confirm the Resurrect call is still at vtable offset +0x9C8, then add
// the version below and rebuild.

#include <SFSE/SFSE.h>
#include <RE/Starfield.h>

#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
	constexpr std::string_view kScriptName = "Mojo_Native";

	constexpr REL::Version kVerifiedVersions[] = {
		REL::Version(1, 16, 244, 0),
	};

	bool IsVerifiedVersion(const REL::Version& a_version)
	{
		for (const auto& v : kVerifiedVersions) {
			if (v == a_version) {
				return true;
			}
		}
		return false;
	}

	// ---- gear snapshot ----------------------------------------------------------

	using GearCounts = std::unordered_map<RE::TESBoundObject*, std::uint32_t>;

	std::mutex                                     g_snapshotLock;
	std::unordered_map<RE::TESFormID, GearCounts> g_snapshots;  // actor form ID -> counts

	bool IsTrackedGear(const RE::TESBoundObject* a_object)
	{
		return a_object && (a_object->IsArmor() || a_object->IsWeapon());
	}

	// Entries flagged kTemporary are engine-granted, short-lived items (one showed up
	// after some revives as 000546CC). They're not duplicates; leave them alone.
	bool IsTrackedEntry(const RE::BGSInventoryItem& a_item)
	{
		return IsTrackedGear(a_item.object) && !a_item.flags.any(RE::BGSInventoryItem::Flag::kTemporary);
	}

	std::uint32_t StackTotal(const RE::BGSInventoryItem& a_item)
	{
		std::uint32_t total = 0;
		for (const auto& stack : a_item.stacks) {
			total += stack.count;
		}
		return total;
	}

	GearCounts CountGear(RE::Actor* a_actor)
	{
		GearCounts counts;
		if (const auto inv = a_actor->inventoryList.LockRead(); *inv) {
			for (const auto& item : (*inv)->data) {
				if (IsTrackedEntry(item)) {
					counts[item.object] += StackTotal(item);
				}
			}
		}
		return counts;
	}

	// ---- natives ------------------------------------------------------------------

	bool IsAvailable(std::monostate)
	{
		// Only ever bound on a verified version, so reaching this means we're safe.
		return true;
	}

	void ReviveKeepLook(std::monostate, RE::Actor* a_actor)
	{
		if (!a_actor) {
			REX::WARN("ReviveKeepLook: called with None");
			return;
		}

		// Look the actor up again on the main thread instead of holding the raw
		// pointer across threads; it may have been unloaded or deleted meanwhile.
		const auto formID = a_actor->GetFormID();
		SFSE::GetTaskInterface()->AddTask([formID]() {
			auto actor = RE::TESForm::LookupByID<RE::Actor>(formID);
			if (!actor) {
				REX::WARN("ReviveKeepLook: actor {:08X} no longer exists", formID);
				return;
			}

			{
				// Keep the FIRST snapshot as the baseline. Extra copies appear when the
				// actor dies (1 -> 3 -> 7 -> 15 over repeated cycles), so re-snapshotting
				// on every revive would bake the duplicates into the baseline.
				std::scoped_lock lock(g_snapshotLock);
				if (!g_snapshots.contains(formID)) {
					g_snapshots[formID] = CountGear(actor);
				}
			}

			actor->Resurrect(false, true);  // keep inventory (and generated look), attach 3D
			REX::INFO("ReviveKeepLook: revived {:08X} without inventory reset", formID);
		});
	}

	void TrimDuplicateGear(std::monostate, RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}

		const auto formID = a_actor->GetFormID();
		SFSE::GetTaskInterface()->AddTask([formID]() {
			auto actor = RE::TESForm::LookupByID<RE::Actor>(formID);
			if (!actor) {
				return;
			}

			GearCounts snapshot;
			{
				std::scoped_lock lock(g_snapshotLock);
				const auto it = g_snapshots.find(formID);
				if (it == g_snapshots.end()) {
					return;  // never revived by ReviveKeepLook: nothing to compare against
				}
				snapshot = it->second;
			}

			// Work out how many of each item are over the baseline.
			GearCounts excess;
			for (const auto& [object, count] : CountGear(actor)) {
				const auto before = snapshot.contains(object) ? snapshot[object] : 0u;
				if (count > before) {
					excess[object] = count - before;
					REX::INFO("TrimDuplicateGear: {:08X} has {} x {:08X}, baseline {}",
						formID, count, object->GetFormID(), before);
				}
			}
			if (excess.empty()) {
				REX::INFO("TrimDuplicateGear: {:08X} matches its baseline", formID);
				return;
			}

			// Diagnostic: dump every entry of the over-baseline items so the log shows
			// how the copies are split (separate entries vs stacks, instance data, worn).
			if (const auto inv = actor->inventoryList.LockRead(); *inv) {
				const auto& data = (*inv)->data;
				for (std::int32_t i = 0; i < static_cast<std::int32_t>(data.size()); ++i) {
					const auto& item = data[i];
					if (!excess.contains(item.object)) {
						continue;
					}
					REX::INFO("  entry {} obj {:08X} total {} stacks {} equipped {} flags {:X} instance {}",
						i, item.object->GetFormID(), StackTotal(item), item.stacks.size(),
						item.IsEquipped(), item.flags.underlying(),
						static_cast<const void*>(item.instanceData.get()));
				}
			}

			// Collect removals while holding the lock. Duplicates of worn gear stack
			// into the SAME (equipped) entry, so equipped entries are trimmed too, but
			// always keep one there. Unequipped entries go first.
			struct Removal
			{
				RE::TESBoundObject*                   object;
				RE::BSTSmartPointer<RE::TBO_InstanceData> instanceData;
				std::int32_t                          index;
				std::int32_t                          count;
				bool                                  wasEquipped;
			};
			std::vector<Removal> removals;
			if (const auto inv = actor->inventoryList.LockRead(); *inv) {
				const auto& data = (*inv)->data;
				for (const bool equippedPass : { false, true }) {
					for (std::int32_t i = 0; i < static_cast<std::int32_t>(data.size()); ++i) {
						const auto& item = data[i];
						if (item.IsEquipped() != equippedPass || !IsTrackedEntry(item)) {
							continue;
						}
						const auto it = excess.find(item.object);
						if (it == excess.end() || it->second == 0) {
							continue;
						}
						const auto total = StackTotal(item);
						const auto keep = equippedPass ? 1u : 0u;
						const auto take = total > keep ? std::min(it->second, total - keep) : 0u;
						if (take > 0) {
							removals.push_back({ item.object, item.instanceData, i, static_cast<std::int32_t>(take), equippedPass });
							it->second -= take;
						}
					}
				}
			}

			// Remove after releasing the lock, highest index first so earlier indices
			// stay valid if an entry disappears.
			std::ranges::sort(removals, std::ranges::greater{}, &Removal::index);
			std::uint32_t removed = 0;
			for (const auto& r : removals) {
				// Built like the game's own RemoveItemFunctor request: object plus its
				// instance data, index -1. Without the instance data the engine matched
				// nothing for modded gear (spacesuit pieces), so nothing was removed.
				RE::RemoveItemRequest request{};
				request.object = r.object;
				request.instanceData = r.instanceData;
				request.inventoryIndex = -1;
				request.count = r.count;
				request.reason = RE::ITEM_TRANSFER_REASON::kScriptRemoveItem;
				std::uint32_t handle = 0;
				actor->RemoveItem(handle, request);
				removed += static_cast<std::uint32_t>(r.count);
			}

			// Verify: count again so the log shows whether the engine really removed them.
			std::uint32_t leftOver = 0;
			for (const auto& [object, count] : CountGear(actor)) {
				const auto before = snapshot.contains(object) ? snapshot[object] : 0u;
				if (count > before) {
					leftOver += count - before;
				}
			}
			REX::INFO("TrimDuplicateGear: requested removal of {} item(s) from {:08X}; {} still over baseline",
				removed, formID, leftOver);

			// If trimming an equipped entry took the worn copy, put one back on.
			for (const auto& r : removals) {
				if (!r.wasEquipped) {
					continue;
				}
				bool stillEquipped = false;
				if (const auto inv = actor->inventoryList.LockRead(); *inv) {
					for (const auto& item : (*inv)->data) {
						if (item.object == r.object && item.IsEquipped()) {
							stillEquipped = true;
							break;
						}
					}
				}
				if (!stillEquipped) {
					const RE::BGSObjectInstance instance(r.object, r.instanceData.get());
					RE::ActorEquipManager::GetSingleton()->EquipObject(actor, instance, nullptr, false, true, false, true, false);
					REX::INFO("TrimDuplicateGear: re-equipped {:08X} on {:08X}", r.object->GetFormID(), formID);
				}
			}
		});
	}

	// ---- registration -------------------------------------------------------------

	bool g_versionOK = false;

	bool RegisterNatives()
	{
		if (!g_versionOK) {
			return false;  // already logged in SFSEPlugin_Load
		}

		const auto gameVM = RE::GameVM::GetSingleton();
		const auto vm = gameVM ? gameVM->GetVM() : nullptr;
		if (!vm) {
			REX::ERROR("Papyrus VM not available; natives not registered");
			return false;
		}
		vm->BindNativeMethod(kScriptName, "IsAvailable", IsAvailable, true, false);
		vm->BindNativeMethod(kScriptName, "ReviveKeepLook", ReviveKeepLook, true, false);
		vm->BindNativeMethod(kScriptName, "TrimDuplicateGear", TrimDuplicateGear, true, false);
		REX::INFO("Registered {} natives", kScriptName);
		return true;
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		// The Papyrus VM exists once game data has loaded.
		if (a_msg && a_msg->type == SFSE::MessagingInterface::kPostDataLoad) {
			RegisterNatives();
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);

	const auto runtime = a_sfse->RuntimeVersion();
	g_versionOK = IsVerifiedVersion(runtime);
	if (g_versionOK) {
		REX::INFO("Starfield {} is verified; natives will be registered", runtime.string());
	} else {
		REX::WARN(
			"Starfield {} is NOT a verified version; natives disabled, scripts will use "
			"plain Resurrect. Verify the Resurrect vtable slot and rebuild to enable.",
			runtime.string());
	}

	SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
