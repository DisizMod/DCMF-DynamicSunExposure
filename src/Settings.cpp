// DCMF - Dynamic Sun Exposure -- sun tan that follows what an actor wears, for Skyrim SE/AE
// Copyright (C) 2026 DisizMod
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "Settings.h"

#include "Bake.h"
#include "Provider.h"
#include "Tan.h"

namespace dse::settings
{
	namespace
	{
		using Type = DCMF_API::Resources::SettingType;

		struct Entry
		{
			DCMF_API::Resources::SettingInfo info;
			std::vector<const char*> choices;
			std::function<void(float)> set;  // nothing for an action
		};

		constexpr std::uint32_t kRayCounts[]{ 1, 5, 9, 16, 32 };

		// Every generation setting of a preset; choices as their index, toggles 0 or 1
		struct Preset
		{
			float rays, softening, blur, noise, noiseSize, wobble, wobbleSize, patch, patchSize;
			float fadeCurve, featherByLine, scaleByArmor, minWidth, jitter, spread, sunMode, reach, fadeByReach, minAlpha;
		};
		constexpr Preset kPresets[]{
			{ 0, 1, 0.1f, 0.f, 0.5f, 0.f, 0.5f, 0.f, 8.f, 1, 0, 0, 0.f, 0, 24.2f, 0, 10.f, 1, 0.1f },          // sharp
			{ 0, 1, 0.5f, 0.1f, 0.5f, 0.1f, 0.5f, 0.15f, 8.f, 3, 1, 1, 0.2f, 0, 24.2f, 0, 10.f, 1, 0.3f },     // natural
			{ 0, 1, 1.f, 0.1f, 1.f, 0.2f, 1.f, 0.1f, 10.f, 1, 0, 0, 0.f, 0, 24.2f, 0, 10.f, 1, 0.1f },         // soft
		};
		constexpr std::uint32_t kDefaultPreset = 1;
		constexpr float kCustomPreset = static_cast<float>(std::size(kPresets));  // the choice after the presets: what the user set by hand
		constexpr auto kGeneration = "Tan Generator/Generation settings";

		DCMF_API::Resources::IResourcesInterface* g_api = nullptr;
		std::vector<Entry> g_entries;
		bool g_bRegistering = false;  // the values DCMF hands back as each is registered; a preset is not applied over them
		bool g_bApplying = false;     // a preset setting its values, which leaves it picked
		float g_preset = kDefaultPreset;

		// The softening as picked, made into the bake's method: under kBodyWidth over the texture, from it over the body; a blur
		// scaled by the armor's distance is over the texture whatever the width
		constexpr float kBodyWidth = 0.5f;
		std::uint32_t g_softening = 1;  // none, blur, feather
		bool g_bScaleByArmor = false;

		void UpdateSoftening()
		{
			const bool bBody = bake::Softness() >= kBodyWidth;
			bake::Softening() = g_softening == 0 ? 0 : g_softening == 1 ? (g_bScaleByArmor ? 5 : bBody ? 1 : 6) : (bBody ? 3 : 4);
			bake::FeatherByCloth() = false;
		}

		void ForPlayer(void (*a_action)(RE::Actor*))
		{
			tan::OnMainThread([a_action] {
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					a_action(player);
				}
			});
		}

		class Listener : public DCMF_API::Resources::ISettingsListener
		{
		public:
			void OnSettingChanged(const char* a_key, float a_value) noexcept override
			{
				const auto it = std::ranges::find_if(g_entries, [&](const Entry& a_entry) { return std::string_view(a_entry.info.key) == a_key; });
				if (it != g_entries.end() && it->set) {
					it->set(a_value);
				}
				// A generation setting edited by hand: the preset no longer describes them
				if (it != g_entries.end() && !g_bRegistering && !g_bApplying && g_api && g_preset != kCustomPreset && it->info.section && std::string_view(it->info.section) == kGeneration) {
					(void)g_api->SetSetting("preset", kCustomPreset);
				}
			}

			// Run on the main thread, where the bake and the spells may go
			void OnAction(const char* a_key) noexcept override
			{
				const std::string_view key = a_key;
				if (key == "bakeAgain") {
					ForPlayer([](RE::Actor* a_actor) { provider::Rebake(a_actor); });
				} else if (key == "giveSpells") {
					ForPlayer([](RE::Actor* a_actor) { tan::GiveSpells(a_actor); });
				} else if (key == "resetTan") {
					ForPlayer([](RE::Actor* a_actor) { tan::Reset(a_actor); });
				} else if (key == "saveTexture") {
					ForPlayer([](RE::Actor* a_actor) { spdlog::info("settings: {}", provider::Dump(a_actor)); });
				}
			}

			std::uint32_t GetRows(const char* a_key, RE::Actor* a_actor, DCMF_API::Resources::SettingRow* a_rows, std::uint32_t a_max) noexcept override
			{
				// Every actor with a tan, whoever is selected
				if (std::string_view(a_key) == "actors") {
					std::uint32_t count = 0;
					for (const auto& held : tan::HeldActors()) {
						if (count == a_max) {
							break;
						}
						auto* form = RE::TESForm::LookupByID(held.actor);
						const auto label = std::format("{} ({:08X}): level {:.2f}, {} outfit{}", form ? form->GetName() : "not loaded", held.actor, held.level, held.outfits, held.outfits == 1 ? "" : "s");
						auto& row = a_rows[count++];
						std::snprintf(row.label, sizeof(row.label), "%s", label.c_str());
						row.id = held.actor;
					}
					return count;
				}
				if (std::string_view(a_key) != "blacklist") {
					return 0;
				}
				std::uint32_t count = 0;
				for (const auto& [armor, bBlacklisted] : provider::WornArmors(a_actor)) {
					if (count == a_max) {
						break;
					}
					auto* file = armor->GetFile(0);
					const auto label = std::format("{} ({} 0x{:X})", armor->GetName(), file ? file->GetFilename() : "?", armor->GetLocalFormID());
					auto& row = a_rows[count++];
					std::snprintf(row.label, sizeof(row.label), "%s", label.c_str());
					row.id = armor->GetFormID();
					row.bDisabled = bBlacklisted;
				}
				return count;
			}

			void OnRowAction(const char* a_key, std::uint64_t a_id) noexcept override
			{
				if (std::string_view(a_key) == "blacklist") {
					provider::Blacklist(static_cast<RE::FormID>(a_id));
				} else if (std::string_view(a_key) == "actors") {
					tan::OnMainThread([actor = static_cast<RE::FormID>(a_id)] { tan::Clear(actor); });
				}
			}
		};
		Listener g_listener;

		// A preset picked: its values set through DCMF, so it shows and saves them
		void ApplyPreset(float a_index)
		{
			g_preset = a_index;
			if (g_bRegistering || !g_api || a_index >= kCustomPreset) {
				return;
			}
			const auto& preset = kPresets[(std::min)(static_cast<std::size_t>((std::max)(a_index, 0.f)), std::size(kPresets) - 1)];
			g_bApplying = true;
			for (const auto& [key, value] : { std::pair{ "rays", preset.rays }, std::pair{ "softeningType", preset.softening }, std::pair{ "scaleByArmor", preset.scaleByArmor }, std::pair{ "blur", preset.blur },
					 std::pair{ "noiseStrength", preset.noise }, std::pair{ "noiseSize", preset.noiseSize }, std::pair{ "wobble", preset.wobble }, std::pair{ "wobbleSize", preset.wobbleSize },
					 std::pair{ "patchStrength", preset.patch }, std::pair{ "patchSize", preset.patchSize }, std::pair{ "fadeCurve", preset.fadeCurve },
					 std::pair{ "featherByLine", preset.featherByLine }, std::pair{ "minWidth", preset.minWidth }, std::pair{ "jitter", preset.jitter }, std::pair{ "spread", preset.spread },
					 std::pair{ "sunMode", preset.sunMode }, std::pair{ "reach", preset.reach }, std::pair{ "fadeByReach", preset.fadeByReach }, std::pair{ "minAlpha", preset.minAlpha } }) {
				(void)g_api->SetSetting(key, value);
			}
			g_bApplying = false;
		}

		Entry Number(const char* a_key, const char* a_section, const char* a_label, const char* a_description, float a_default, float a_min, float a_max, const char* a_format, bool a_bLog, std::function<void(float)> a_set)
		{
			Entry entry{ .set = std::move(a_set) };
			entry.info = { .key = a_key, .section = a_section, .label = a_label, .description = a_description, .type = Type::Number, .defaultValue = a_default, .min = a_min, .max = a_max, .format = a_format, .bLogarithmic = a_bLog };
			return entry;
		}

		Entry Toggle(const char* a_key, const char* a_section, const char* a_label, const char* a_description, bool a_bDefault, std::function<void(float)> a_set)
		{
			Entry entry{ .set = std::move(a_set) };
			entry.info = { .key = a_key, .section = a_section, .label = a_label, .description = a_description, .type = Type::Bool, .defaultValue = a_bDefault ? 1.f : 0.f };
			return entry;
		}

		Entry Choice(const char* a_key, const char* a_section, const char* a_label, const char* a_description, std::uint32_t a_default, std::vector<const char*> a_choices, std::function<void(float)> a_set)
		{
			Entry entry{ .choices = std::move(a_choices), .set = std::move(a_set) };
			entry.info = { .key = a_key, .section = a_section, .label = a_label, .description = a_description, .type = Type::Choice, .defaultValue = static_cast<float>(a_default) };
			return entry;
		}

		Entry Action(const char* a_key, const char* a_section, const char* a_label, const char* a_description)
		{
			Entry entry;
			entry.info = { .key = a_key, .section = a_section, .label = a_label, .description = a_description, .type = Type::Action };
			return entry;
		}

		Entry List(const char* a_key, const char* a_section, const char* a_label, const char* a_description, const char* a_button)
		{
			Entry entry;
			entry.info = { .key = a_key, .section = a_section, .label = a_label, .description = a_description, .type = Type::List, .format = a_button };
			return entry;
		}

		// Drawn beside the entry before it
		Entry SameLine(Entry a_entry)
		{
			a_entry.info.bSameLine = true;
			return a_entry;
		}

		// Shown only while other settings have one of their values, "softeningType=1;scaleByArmor=1"
		Entry VisibleIf(const char* a_condition, Entry a_entry)
		{
			a_entry.info.visibleIf = a_condition;
			return a_entry;
		}

		// A mask side from its choice: 1024, 2048 or 4096
		std::uint32_t SideOf(float a_index)
		{
			return 1024u << static_cast<std::uint32_t>(std::clamp(a_index, 0.f, 2.f));
		}

		std::uint32_t SizeChoice(std::uint32_t a_side)
		{
			return a_side >= 4096 ? 2 : a_side >= 2048 ? 1 : 0;
		}
	}

	void Register(DCMF_API::Resources::IResourcesInterface* a_api)
	{
		if (!a_api) {
			return;
		}
		g_api = a_api;
		const auto& preset = kPresets[kDefaultPreset];
		const auto u = [](std::uint32_t& a_out) { return [&a_out](float a_value) { a_out = static_cast<std::uint32_t>(a_value); }; };
		const auto f = [](float& a_out) { return [&a_out](float a_value) { a_out = a_value; }; };
		const auto b = [](bool& a_out) { return [&a_out](float a_value) { a_out = a_value != 0.f; }; };
		constexpr auto gameplay = "Gameplay";
		constexpr auto provider = "Tan Generator";
		constexpr auto generation = kGeneration;
		constexpr auto vampire = "Vampire Visual Generator";
		constexpr auto debug = "Debug & Performance";
		constexpr auto blacklist = "Blacklist";
		constexpr auto actors = "DSE Actors";

		const DCMF_API::Resources::SectionInfo sections[]{
			{ .path = gameplay, .description = "Exposure rises outdoors during the day and falls indoors or at night; each armor piece has its own exposure level." },
			{ .path = provider, .description = "Tan generation settings." },
			{ .path = generation, .description = "How the tan's masks are baked. Editing one sets the tan preset to Custom.", .bClosed = true },
			{ .path = vampire, .description = "Cracks and blisters, as a normal map in the skin.", .bClosed = true },
			{ .path = debug, .bClosed = true },
			{ .path = blacklist, .description = "Armor that casts no shade: the skin under it tans as if bare.", .bClosed = true },
			{ .path = actors, .description = "Every actor with a tan, loaded or not.", .bClosed = true },
		};
		for (const auto& section : sections) {
			if (const auto result = a_api->RegisterSection(section); result != DCMF_API::Resources::APIResult::OK) {
				spdlog::error("settings: DCMF refused the section '{}' (result {})", section.path, static_cast<int>(result));
			}
		}

		g_entries = {
			Number("hoursToTan", gameplay, "Time to max exposure", "Game hours in full sun from no exposure to the most.", tan::HoursToTan(), 0.1f, 200.f, "%.1f game hours", true, f(tan::HoursToTan())),
			Number("hoursToFade", gameplay, "Time from max to 0 exposure", "Game hours out of the sun from the most exposure to none.", tan::HoursToFade(), 0.1f, 2000.f, "%.1f game hours", true, f(tan::HoursToFade())),
			Number("minWearHours", gameplay, "Delay before equipped armor exposure starts", "Game hours in the sun a piece must be worn before it leaves a line; until then the skin under it tans as if it were off.", tan::MinWearHours(), 0.f, 24.f, "%.2f game hours", false, f(tan::MinWearHours())),
			Number("minOffHours", gameplay, "Delay before removed armor recovery starts", "Game hours in the sun a piece must be off before the skin under it tans; until then it shades as if still worn.", tan::MinOffHours(), 0.f, 24.f, "%.2f game hours", false, f(tan::MinOffHours())),
			Number("clearSun", gameplay, "Clear weather multiplier", "How much sun reaches the skin in clear weather; 1 full.", tan::ClearSun(), 0.f, 2.f, "%.2fx", false, f(tan::ClearSun())),
			Number("cloudySun", gameplay, "Cloudy weather multiplier", "How much sun reaches the skin in cloudy weather; 1 full.", tan::CloudySun(), 0.f, 2.f, "%.2fx", false, f(tan::CloudySun())),
			Number("rainSun", gameplay, "Rain weather multiplier", "How much sun reaches the skin in the rain; 1 full.", tan::RainSun(), 0.f, 2.f, "%.2fx", false, f(tan::RainSun())),
			Number("snowSun", gameplay, "Snow weather multiplier", "How much sun reaches the skin in snow; 1 full.", tan::SnowSun(), 0.f, 2.f, "%.2fx", false, f(tan::SnowSun())),
			Number("sunriseSun", gameplay, "Sunrise multiplier", "How much sun reaches the skin while the sun rises, as the region's climate times it; times the weather's. Night has none.", tan::SunriseSun(), 0.f, 2.f, "%.2fx", false, f(tan::SunriseSun())),
			Number("sunsetSun", gameplay, "Sunset multiplier", "How much sun reaches the skin while the sun sets, as the region's climate times it; times the weather's. Night has none.", tan::SunsetSun(), 0.f, 2.f, "%.2fx", false, f(tan::SunsetSun())),
			Number("vampireExposure", gameplay, "Vampire exposure multiplier", "How much faster a vampire burns in the sun than others tan; 1 the same.", tan::VampireExposure(), 0.f, 10.f, "%.2fx", false, f(tan::VampireExposure())),
			Number("vampireRecovery", gameplay, "Vampire recovery multiplier", "How much faster a vampire's burn fades out of the sun than a tan does; 1 the same.", tan::VampireRecovery(), 0.f, 10.f, "%.2fx", false, f(tan::VampireRecovery())),

			Choice("preset", provider, "Tan preset", "How the tan line's edge looks: sets every generation setting. Custom when one of them was edited by hand.", kDefaultPreset,
				{ "Sharp", "Natural", "Soft", "Custom" }, ApplyPreset),
			Choice("size", provider, "Body tan quality", "The side in texels of the body's tan and its masks. Takes effect on the next bake.", SizeChoice(bake::Size()), { "1024", "2048", "4096" },
				[](float a_value) { bake::Size() = SideOf(a_value); }),
			Choice("smallSize", provider, "Hand tan quality", "The side in texels of the hands' and other skins' tan and their masks. Takes effect on the next bake.", SizeChoice(bake::SmallSize()), { "1024", "2048", "4096" },
				[](float a_value) { bake::SmallSize() = SideOf(a_value); }),
			Choice("headSize", provider, "Head tan quality", "The side in texels of the head's tan and its masks. Takes effect on the next bake.", SizeChoice(bake::HeadSize()), { "1024", "2048", "4096" },
				[](float a_value) { bake::HeadSize() = SideOf(a_value); }),

			Choice("softeningType", generation, "Softening", "How the tan line's edge is softened: under 0.5 units of width over the texture, from it over the body.", static_cast<std::uint32_t>(preset.softening),
				{ "None", "Blur", "Feather" }, [](float a_value) { g_softening = static_cast<std::uint32_t>(a_value); UpdateSoftening(); }),
			VisibleIf("softeningType=1,2", Number("blur", generation, "Softening width", "The softening's width, in game units: under 0.5 over the texture, from it over the body. Scaled by the armor's distance, the widest.", preset.blur, 0.f, 8.f, "%.2f units", false, [](float a_value) { bake::Softness() = a_value; UpdateSoftening(); })),
			VisibleIf("softeningType=2", Choice("fadeCurve", generation, "Feather curve", "How the feathers fade over their width.", static_cast<std::uint32_t>(preset.fadeCurve), { "Linear", "S-curve", "Fast at the line", "Slow at the line" }, u(bake::FadeCurve()))),
			VisibleIf("softeningType=2", Toggle("featherByLine", generation, "Feather width by the line's thickness", "Under 0.5 units of width: no wider than the covered line is thick.", preset.featherByLine != 0.f, b(bake::FeatherByLine()))),
			VisibleIf("softeningType=1", Toggle("scaleByArmor", generation, "Scale with armor distance", "The blur as wide as the armor is far from the skin times the cone's spread, at most the softening width; always over the texture.", preset.scaleByArmor != 0.f, [](float a_value) { g_bScaleByArmor = a_value != 0.f; UpdateSoftening(); })),
			VisibleIf("softeningType=1;scaleByArmor=1", Number("minWidth", generation, "Minimum softening width", "No narrower than this, in game units; the softening width is the widest.", preset.minWidth, 0.f, 4.f, "%.2f units", false, f(bake::MinWidth()))),
			Number("noiseStrength", generation, "Edge noise", "Noise over the body moving soft edges, so a fade is not airbrushed.", preset.noise, 0.f, 1.f, "%.2f", false, f(bake::NoiseStrength())),
			Number("noiseSize", generation, "Edge noise size", "The edge noise's features, in game units.", preset.noiseSize, 0.5f, 20.f, "%.1f units", true, f(bake::NoiseSize())),
			Number("wobble", generation, "Line wobble", "How far noise moves the line itself, sharp or soft, in game units.", preset.wobble, 0.f, 3.f, "%.2f units", false, f(bake::Wobble())),
			Number("wobbleSize", generation, "Line wobble size", "The wobble's features, in game units.", preset.wobbleSize, 0.5f, 20.f, "%.1f units", true, f(bake::WobbleSize())),
			Number("patchStrength", generation, "Patchiness", "How much the tan thins in places, in uneven patches over the body; 0 even.", preset.patch, 0.f, 1.f, "%.2f", false, f(bake::PatchStrength())),
			Number("patchSize", generation, "Patch size", "The patches' size, in game units.", preset.patchSize, 1.f, 40.f, "%.1f units", true, f(bake::PatchSize())),
			Choice("rays", generation, "Rays per texel", "Rays out of each texel of skin: one along its normal, the rest in a cone round it.", static_cast<std::uint32_t>(preset.rays), { "1", "5", "9", "16", "32" },
				[](float a_value) { bake::Rays() = kRayCounts[(std::min)(static_cast<std::size_t>((std::max)(a_value, 0.f)), std::size(kRayCounts) - 1)]; }),
			VisibleIf("rays=1,2,3,4", Toggle("jitter", generation, "Jittered rays", "The cone's rays spread over its disc and turned by noise over the body, rather than on its rim.", preset.jitter != 0.f, b(bake::Jitter()))),
			VisibleIf("rays=1,2,3,4", Number("spread", generation, "Cone spread", "The cone's half angle, in degrees.", preset.spread, 0.f, 60.f, "%.1f degrees", false, f(bake::Spread()))),
			Choice("sunMode", generation, "Sun facing", "Whether skin turned from the sky tans less: the rays alone, or also how much it faces 21 suns, summed or the best one. Takes effect on the next bake.",
				static_cast<std::uint32_t>(preset.sunMode), { "Rays only", "21 suns, summed", "21 suns, best one" }, u(bake::SunMode())),
			Number("reach", generation, "Armor shade reach", "How far from the skin armor still shades it, in game units. Takes effect on the next bake.", preset.reach, 0.5f, 30.f, "%.1f units", false, f(bake::Reach())),
			Toggle("fadeByReach", generation, "Fade the shade by the reach", "Armor shades fully where it touches the skin and less the further it is, none at the reach. Takes effect on the next bake.", preset.fadeByReach != 0.f, b(bake::FadeByReach())),
			Number("minAlpha", generation, "Minimum armor alpha", "See-through armor shades from none at this alpha to full when opaque, times the fade by the reach, whatever the armor's own threshold. Takes effect on the next bake.", preset.minAlpha, 0.f, 1.f, "%.2f", false, f(bake::MinAlpha())),

			Number("crackSize", vampire, "Crack size", "How far apart the burn's cracks are, in game units. Takes effect on the next bake.", bake::CrackSize(), 0.2f, 10.f, "%.2f units", true, f(bake::CrackSize())),
			Number("crackWidth", vampire, "Crack width", "How wide a crack is, in game units. Takes effect on the next bake.", bake::CrackWidth(), 0.005f, 0.5f, "%.3f units", true, f(bake::CrackWidth())),
			Number("crackDepth", vampire, "Crack depth", "How deep a crack is, in game units. Takes effect on the next bake.", bake::CrackDepth(), 0.f, 0.3f, "%.3f units", false, f(bake::CrackDepth())),
			Number("blisterSize", vampire, "Blister size", "How big a blister is, in game units. Takes effect on the next bake.", bake::BlisterSize(), 0.05f, 2.f, "%.2f units", true, f(bake::BlisterSize())),
			Number("blisterDensity", vampire, "Blister density", "The share of the skin's small cells that blister. Takes effect on the next bake.", bake::BlisterDensity(), 0.f, 1.f, "%.2f", false, f(bake::BlisterDensity())),
			Number("burnStrength", vampire, "Burn strength", "How strongly the burn bends the light, times the tan. Takes effect on the next bake.", bake::BurnStrength(), 0.f, 4.f, "%.2f", false, f(bake::BurnStrength())),

			Number("bakeBudget", debug, "Max time per frame for generation", "Milliseconds a frame may spend baking masks; more bakes a load's masks sooner, with longer frames. A frame's first bake always goes.", provider::BakeBudget(), 1.f, 50.f, "%.0f ms", true, f(provider::BakeBudget())),
			Number("masksKept", debug, "Max cached armor masks", "Armor pieces' masks kept for outfits yet to form; each outfit keeps its own. Fewer use less video memory, and a piece worn again in a new outfit is baked again.", static_cast<float>(provider::MasksKept()), 1.f, 256.f, "%.0f", true,
				[](float a_value) { provider::MasksKept() = static_cast<std::size_t>(std::lround(a_value)); }),
			Action("bakeAgain", debug, "Regenerate", "The player's masks and burn baked again from the files, with the settings as they are now."),
			SameLine(Action("resetTan", debug, "Reset exposure", "No exposure and no outfits for the player, as if never in the sun.")),
			SameLine(Action("giveSpells", debug, "Add tan spells", "The four spells that tan fully or clear, on oneself and aimed.")),
			Action("saveTexture", debug, "Save player tan texture", "The tan as a DDS beside the log; the log says where."),

			List("blacklist", blacklist, "Worn armor", "What the actor selected in DCMF wears. Kept in custom.blacklist.json.", "Blacklist"),
			List("actors", actors, "Actors", "Each actor's tan level and the outfits it is left from. Clear forgets it, as if never in the sun.", "Clear"),
		};

		g_bRegistering = true;
		for (auto& entry : g_entries) {
			entry.info.choices = entry.choices.data();
			entry.info.choiceCount = static_cast<std::uint32_t>(entry.choices.size());
			if (const auto result = a_api->RegisterSetting(entry.info, &g_listener); result != DCMF_API::Resources::APIResult::OK) {
				spdlog::error("settings: DCMF refused the setting '{}' (result {})", entry.info.key, static_cast<int>(result));
			}
		}
		g_bRegistering = false;
	}
}
