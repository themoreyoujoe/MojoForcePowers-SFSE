// MojoPowerPress - SFSE plugin
//
// PlayerControls::StarbornPowerHandler::ProcessButton (vtable slot 8, 0x1412BE660 on
// 1.16.244) only casts the equipped power when the button event has value 0 (released)
// and a hold time below 0.4 s. This wraps it: on the first press event it hands the
// original the event, temporarily changed to look like a quick release, so the power casts on
// press through the engine's own path; the real release is swallowed so it cannot cast
// a second time. Held-button repeats pass through untouched. On release, a Concentration
// power is stopped through the engine's caster interrupt (0x141757EF0, as Papyrus
// InterruptCast does), so holding the button keeps a concentration power casting.
//
// It also writes the button state to the GlobalVariable named by sHeldGlobal (1 while
// held, 0 on release) so Papyrus channels can end on release.
//
// Settings: Data\SFSE\Plugins\MojoPowerPress.ini (optional).
//
// VERSION GUARD: nothing is installed unless the game is 1.16.244 and the vtable slot and
// function prologue are exactly as expected.

#include <SFSE/SFSE.h>
#include <RE/Starfield.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

namespace
{
	constexpr REL::Version   kVerifiedVersion(1, 16, 244, 0);
	constexpr std::uintptr_t kImageBase = 0x140000000;

	constexpr std::uintptr_t kHandlerVtable = 0x144C43828;
	constexpr std::size_t    kProcessButtonIndex = 8;
	constexpr std::uintptr_t kProcessButton = 0x1412BE660;
	constexpr std::uint8_t   kPrologue[] = { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x40, 0xC5, 0xF8, 0x57, 0xC0, 0xC5, 0xF8, 0x2E, 0x42, 0x48 };

	constexpr std::size_t kEventValue = 0x48;
	constexpr std::size_t kEventHeldSecs = 0x4C;

	using ProcessButton_t = void (*)(void*, void*);
	ProcessButton_t g_original = nullptr;

	struct Settings
	{
		bool        castOnPress = true;
		bool        debugLog = false;
		std::string heldGlobal = "Mojo_PowerButtonHeld";
		bool        stopConcentration = true;
		std::string releaseAnimEvent = "RingOuter_Success";
		float       minHoldSeconds = 0.6f;
	} g_settings;

	std::atomic<bool>                     g_down = false;
	std::atomic<std::uint32_t>            g_pressGen = 0;
	std::chrono::steady_clock::time_point g_pressTime;
	RE::TESGlobal*                        g_held = nullptr;

	constexpr std::uintptr_t kInterruptCaster = 0x141757EF0;
	constexpr std::uint8_t   kInterruptPrologue[] = { 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x83, 0xB9, 0x28, 0x01, 0x00, 0x00, 0x00 };
	constexpr std::size_t    kActorPowerCaster = 0x318;
	constexpr std::size_t    kPlayerEquippedPower = 0x338;

	using InterruptCaster_t = void (*)(void*, bool);
	InterruptCaster_t g_interrupt = nullptr;

	void SetHeld(bool a_down)
	{
		if (g_held) {
			g_held->value = a_down ? 1.0f : 0.0f;
		}
	}

	REL::Offset Off(std::uintptr_t a_abs) { return REL::Offset(a_abs - kImageBase); }

	float& Field(void* a_event, std::size_t a_offset)
	{
		return *reinterpret_cast<float*>(static_cast<std::uint8_t*>(a_event) + a_offset);
	}

	void LoadSettings()
	{
		std::ifstream in("Data\\SFSE\\Plugins\\MojoPowerPress.ini");
		if (!in) {
			REX::INFO("No MojoPowerPress.ini; using defaults");
			return;
		}
		std::string line;
		while (std::getline(in, line)) {
			const auto semi = line.find(';');
			if (semi != std::string::npos) {
				line.resize(semi);
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			auto key = line.substr(0, eq);
			auto val = line.substr(eq + 1);
			std::erase_if(key, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
			std::erase_if(val, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
			const bool on = val == "1" || val == "true";
			if (key == "bCastOnPress") {
				g_settings.castOnPress = on;
			} else if (key == "bDebugLog") {
				g_settings.debugLog = on;
			} else if (key == "sHeldGlobal") {
				g_settings.heldGlobal = val;
			} else if (key == "bStopConcentrationOnRelease") {
				g_settings.stopConcentration = on;
			} else if (key == "sReleaseAnimEvent") {
				g_settings.releaseAnimEvent = val;
			} else if (key == "fMinHoldSeconds") {
				try {
					g_settings.minHoldSeconds = std::stof(val);
				} catch (...) {}
			}
		}
		REX::INFO("Settings: castOnPress {} debugLog {} heldGlobal '{}' stopConcentration {}", g_settings.castOnPress,
			g_settings.debugLog, g_settings.heldGlobal, g_settings.stopConcentration);
	}

	void StopConcentrationPower()
	{
		if (!g_settings.stopConcentration || !g_interrupt) {
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		auto* base = reinterpret_cast<std::uint8_t*>(player);
		auto* form = *reinterpret_cast<RE::TESForm**>(base + kPlayerEquippedPower);
		if (!form || !form->Is(RE::FormType::kSPEL)) {
			if (g_settings.debugLog) {
				REX::INFO("  skip: equipped power slot holds {} (type {})", form ? std::format("{:08X}", form->GetFormID()) : "nothing",
					form ? static_cast<int>(form->GetFormType()) : -1);
			}
			return;
		}
		auto* spell = static_cast<RE::SpellItem*>(form);
		const auto castType = spell->GetCastingType();
		if (castType != RE::MagicSystem::CastingType::kConcentration) {
			if (g_settings.debugLog) {
				REX::INFO("  skip: equipped power {:08X} casting type {} (2 = concentration, data byte {})", form->GetFormID(),
					static_cast<int>(castType), static_cast<int>(spell->data.castingType.underlying()));
			}
			return;
		}
		auto* caster = *reinterpret_cast<void**>(base + kActorPowerCaster);
		if (!caster) {
			if (g_settings.debugLog) {
				REX::INFO("  skip: power {:08X} has no power-slot caster", form->GetFormID());
			}
			return;
		}
		if (g_settings.debugLog) {
			REX::INFO("  concentration power {:08X} -> interrupt", form->GetFormID());
		}
		g_interrupt(caster, false);
		if (!g_settings.releaseAnimEvent.empty()) {
			const RE::BSFixedString event(g_settings.releaseAnimEvent.c_str());
			const bool sent = static_cast<RE::IAnimationGraphManagerHolder*>(player)->NotifyAnimationGraphImpl(event);
			if (g_settings.debugLog) {
				REX::INFO("  anim event '{}' -> {}", g_settings.releaseAnimEvent, sent);
			}
		}
	}

	void ProcessButton_Hook(void* a_handler, void* a_event)
	{
		if (!a_event) {
			g_original(a_handler, a_event);
			return;
		}

		const float value = Field(a_event, kEventValue);
		const float held = Field(a_event, kEventHeldSecs);

		if (!g_settings.castOnPress) {
			SetHeld(value != 0.0f);
			g_original(a_handler, a_event);
			return;
		}

		if (value != 0.0f) {
			if (!g_down) {
				g_down = true;
				g_pressTime = std::chrono::steady_clock::now();
				++g_pressGen;
				SetHeld(true);
				if (g_settings.debugLog) {
					REX::INFO("press (held {:.3f}) -> cast", held);
				}
				Field(a_event, kEventValue) = 0.0f;
				Field(a_event, kEventHeldSecs) = 0.0f;
				g_original(a_handler, a_event);
				Field(a_event, kEventValue) = value;
				Field(a_event, kEventHeldSecs) = held;
				return;
			}
			g_original(a_handler, a_event);
			return;
		}

		if (g_settings.debugLog) {
			REX::INFO("release (held {:.3f}) -> swallowed", held);
		}
		g_down = false;
		SetHeld(false);

		// A tap releases before the cast has fired and the graph has reached Hold; stopping
		// then would do nothing and the concentration would start afterwards with the hand
		// stuck up. Stop once fMinHoldSeconds have passed since the press instead, unless
		// the button was pressed again meanwhile.
		const auto elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_pressTime).count();
		if (elapsed >= g_settings.minHoldSeconds) {
			StopConcentrationPower();
			return;
		}
		const auto gen = g_pressGen.load();
		const auto delay = std::chrono::duration<float>(g_settings.minHoldSeconds - elapsed);
		if (g_settings.debugLog) {
			REX::INFO("  early release, stopping in {:.2f} s", delay.count());
		}
		std::thread([gen, delay]() {
			std::this_thread::sleep_for(delay);
			SFSE::GetTaskInterface()->AddTask([gen]() {
				if (g_pressGen.load() == gen && !g_down.load()) {
					StopConcentrationPower();
				}
			});
		}).detach();
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg || a_msg->type != SFSE::MessagingInterface::kPostDataLoad || g_settings.heldGlobal.empty()) {
			return;
		}
		g_held = RE::TESForm::LookupByEditorID<RE::TESGlobal>(g_settings.heldGlobal);
		REX::INFO("Held global '{}': {}", g_settings.heldGlobal,
			g_held ? std::format("{:08X}", g_held->GetFormID()) : "not found");
		SetHeld(false);
	}

	bool InstallHook()
	{
		const auto fn = reinterpret_cast<const std::uint8_t*>(Off(kProcessButton).address());
		if (std::memcmp(fn, kPrologue, sizeof(kPrologue)) != 0) {
			REX::ERROR("ProcessButton at {:X} does not have the expected bytes; hook NOT installed", kProcessButton);
			return false;
		}
		const auto slot = reinterpret_cast<const std::uintptr_t*>(Off(kHandlerVtable).address()) + kProcessButtonIndex;
		if (*slot != Off(kProcessButton).address()) {
			REX::ERROR("StarbornPowerHandler vtable slot {} is not ProcessButton; hook NOT installed", kProcessButtonIndex);
			return false;
		}
		const auto interrupt = reinterpret_cast<const std::uint8_t*>(Off(kInterruptCaster).address());
		if (std::memcmp(interrupt, kInterruptPrologue, sizeof(kInterruptPrologue)) == 0) {
			g_interrupt = reinterpret_cast<InterruptCaster_t>(Off(kInterruptCaster).address());
		} else {
			REX::ERROR("InterruptCaster at {:X} does not have the expected bytes; release will not stop concentration", kInterruptCaster);
		}
		g_original = reinterpret_cast<ProcessButton_t>(Off(kProcessButton).address());
		REL::Relocation<std::uintptr_t> vtbl{ Off(kHandlerVtable) };
		vtbl.write_vfunc(kProcessButtonIndex, ProcessButton_Hook);
		REX::INFO("Installed StarbornPowerHandler::ProcessButton hook");
		return true;
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);

	const auto runtime = a_sfse->RuntimeVersion();
	if (runtime != kVerifiedVersion) {
		REX::WARN("Starfield {} is not verified (built for {}); hook disabled",
			runtime.string(), kVerifiedVersion.string());
		return true;
	}

	LoadSettings();
	if (InstallHook()) {
		SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
	}
	return true;
}
