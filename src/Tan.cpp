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

#include "Tan.h"

#include "Provider.h"

#include <unordered_map>

namespace dse::tan
{
	namespace
	{
		std::mutex g_queueLock;
		std::vector<std::function<void()>> g_queue;

		constexpr const char* kPlugin = "DynamicSunExposure.esp";
		constexpr RE::FormID kExposureKeyword = 0x820, kRecoveryKeyword = 0x821;  // on any mod's effect, its magnitude multiplies the tanning or the fading
		constexpr RE::FormID kArtificialSunKeyword = 0x822, kBlockSunKeyword = 0x823;  // on any mod's effect: its magnitude as sun anywhere, any hour; no sun at all
		std::array<RE::BGSKeyword*, 4> g_keywords{};  // the four above, by local id from 0x820, found once at install
		constexpr RE::FormID kTanFaction = 0x824;                                // an actor's rank in it is its tan level, 0 to 100
		constexpr RE::FormID kVampireKeyword = 0x000A82BB;                       // Skyrim.esm's Vampire, on the vampire races

		float g_vampireExposure = 1.f;
		float g_vampireRecovery = 1.f;
		float g_minWearHours = 1.f;  // game hours in the sun before a piece put on, or taken off, changes the outfit that tans
		float g_minOffHours = 1.f;
		float g_clearSun = 1.f;  // the sun reaching the skin in each weather
		float g_cloudySun = 0.4f;
		float g_rainSun = 0.f;
		float g_snowSun = 0.f;
		float g_sunriseSun = 0.5f;  // the sun's share while the climate's sun rises or sets
		float g_sunsetSun = 0.5f;

		// The magnitudes of every active effect on the actor carrying the keyword
		std::vector<float> Magnitudes(RE::Actor* a_actor, RE::FormID a_keyword)
		{
			auto* keyword = a_keyword >= kExposureKeyword && a_keyword - kExposureKeyword < g_keywords.size() ? g_keywords[a_keyword - kExposureKeyword] : nullptr;
			auto* target = keyword ? a_actor->AsMagicTarget() : nullptr;
			auto* effects = target ? target->GetActiveEffectList() : nullptr;
			std::vector<float> out;
			if (effects) {
				for (auto* effect : *effects) {
					auto* base = effect ? effect->GetBaseObject() : nullptr;
					if (base && !effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled) && base->HasKeyword(keyword)) {
						out.push_back((std::max)(effect->magnitude, 0.f));
					}
				}
			}
			return out;
		}

		// Every active effect on the actor carrying the keyword, its magnitude multiplied in; 1 with none
		float Multiplier(RE::Actor* a_actor, RE::FormID a_keyword)
		{
			float product = 1.f;
			for (const float magnitude : Magnitudes(a_actor, a_keyword)) {
				product *= magnitude;
			}
			return product;
		}

		bool IsVampire(RE::Actor* a_actor)
		{
			auto* vampire = RE::TESForm::LookupByID<RE::BGSKeyword>(kVampireKeyword);
			auto* race = a_actor->GetRace();
			return vampire && (a_actor->HasKeyword(vampire) || (race && race->HasKeyword(vampire)));
		}

		// A worn or lately worn armor: whether the tan counts it, and the hours in the sun it has been otherwise
		struct Piece
		{
			RE::FormID item = 0;
			bool bCounted = false;
			float hours = 0.f;
		};

		struct State
		{
			float lastDay = -1.f;  // the game time it was last brought up to, in days
			std::vector<Outfit> outfits;
			std::vector<Piece> pieces;
			bool bPiecesKnown = false;  // false until first seen: what is worn then counts at once
		};

		bool Has(const std::vector<RE::FormID>& a_items, RE::FormID a_item)
		{
			return std::ranges::find(a_items, a_item) != a_items.end();
		}

		// The armors the tan counts as worn (sorted): one put on counts once worn g_minWearHours in the sun, one taken off
		// until off g_minOffHours
		std::vector<RE::FormID> Counted(State& a_state, const std::vector<RE::FormID>& a_worn, float a_hours)
		{
			for (const auto item : a_worn) {
				if (std::ranges::find(a_state.pieces, item, &Piece::item) == a_state.pieces.end()) {
					a_state.pieces.push_back(Piece{ item, !a_state.bPiecesKnown, 0.f });
				}
			}
			a_state.bPiecesKnown = true;
			for (auto& piece : a_state.pieces) {
				const bool bWorn = Has(a_worn, piece.item);
				if (bWorn == piece.bCounted) {
					piece.hours = 0.f;
				} else if ((piece.hours += a_hours) >= (bWorn ? g_minWearHours : g_minOffHours)) {
					spdlog::info("tan: armor {:08X} {} counted", piece.item, bWorn ? "now" : "no longer");
					piece.bCounted = bWorn;
					piece.hours = 0.f;
				}
			}
			std::erase_if(a_state.pieces, [&](const Piece& a_piece) { return !a_piece.bCounted && !Has(a_worn, a_piece.item); });
			std::vector<RE::FormID> out;
			for (const auto& piece : a_state.pieces) {
				if (piece.bCounted) {
					out.push_back(piece.item);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// The outfit worn tans; past kOutfits the outfit with the least tan is forgotten
		void Record(State& a_state, std::vector<RE::FormID>&& a_items, float a_amount)
		{
			auto it = std::ranges::find(a_state.outfits, a_items, &Outfit::items);
			if (it == a_state.outfits.end()) {
				if (a_state.outfits.size() >= kOutfits) {
					a_state.outfits.erase(std::ranges::min_element(a_state.outfits, {}, &Outfit::amount));
				}
				spdlog::info("tan: sun on a new outfit of {} armors; {} outfits now", a_items.size(), a_state.outfits.size() + 1);
				it = a_state.outfits.insert(a_state.outfits.end(), Outfit{ std::move(a_items), 0.f });
			}
			it->amount = (std::min)(it->amount + a_amount, 1.f);
		}

		float LevelOf(const State& a_state)
		{
			float level = 0.f;
			for (const auto& outfit : a_state.outfits) {
				level += outfit.amount;
			}
			return (std::min)(level, 1.f);
		}

		std::mutex g_lock;
		std::unordered_map<RE::FormID, State> g_states;
		float g_hoursToTan = 30.f;          // game hours in full sun from none to fully tanned
		float g_hoursToFade = 90.f;       // game hours from fully tanned to none

		// How much sun reaches an actor at an hour of the day: none indoors or at night, else the weather's, times the sunrise's or sunset's
		float NaturalSun(RE::Actor* a_actor, float a_hour)
		{
			auto* cell = a_actor->GetParentCell();
			if (!cell || cell->IsInteriorCell()) {
				return 0.f;
			}
			auto* sky = RE::Sky::GetSingleton();
			auto* climate = sky ? sky->currentClimate : nullptr;
			if (!climate) {
				static bool bSaid = false;
				if (!std::exchange(bSaid, true)) {
					spdlog::warn("tan: outdoors with no climate, so no sunrise or sunset to tell day from night; no natural sun");
				}
				return 0.f;
			}
			// Day runs from the climate's sunrise to its sunset, as the sky draws it; its times are in steps of ten minutes
			const auto& timing = climate->timing;
			const auto at = [](std::uint8_t a_step) { return a_step / 6.f; };
			if (a_hour < at(timing.sunrise.begin) || a_hour >= at(timing.sunset.end)) {
				return 0.f;
			}
			const float time = a_hour < at(timing.sunrise.end) ? g_sunriseSun : a_hour >= at(timing.sunset.begin) ? g_sunsetSun : 1.f;
			auto* weather = sky->currentWeather;
			if (!weather) {
				return g_clearSun * time;
			}
			using Flag = RE::TESWeather::WeatherDataFlag;
			if (weather->data.flags.any(Flag::kSnow)) {
				return g_snowSun * time;
			}
			if (weather->data.flags.any(Flag::kRainy)) {
				return g_rainSun * time;
			}
			return (weather->data.flags.any(Flag::kCloudy) ? g_cloudySun : g_clearSun) * time;
		}

		// What the actor's effects give: -1 under a blocking effect, else the strongest artificial sun
		float EffectSun(RE::Actor* a_actor)
		{
			if (!Magnitudes(a_actor, kBlockSunKeyword).empty()) {
				return -1.f;
			}
			const auto artificial = Magnitudes(a_actor, kArtificialSunKeyword);
			return artificial.empty() ? 0.f : (std::min)((std::ranges::max)(artificial), 1.f);
		}

		// The sun reaching the skin at an hour: none under a blocking effect, else the day's or the artificial sun's, whichever is more
		float Sun(RE::Actor* a_actor, float a_hour, float a_effects)
		{
			return a_effects < 0.f ? 0.f : (std::max)(NaturalSun(a_actor, a_hour), a_effects);
		}

		float Sun(RE::Actor* a_actor)
		{
			auto* calendar = RE::Calendar::GetSingleton();
			return Sun(a_actor, calendar ? calendar->GetHour() : 0.f, EffectSun(a_actor));
		}

		// The level as the actor's rank in DSE_TanFaction, for other mods' conditions and scripts; an actor never tanned is left out
		void SetRank(RE::Actor* a_actor, float a_level)
		{
			auto* handler = RE::TESDataHandler::GetSingleton();
			auto* faction = handler ? handler->LookupForm<RE::TESFaction>(kTanFaction, kPlugin) : nullptr;
			if (!faction) {
				static bool bSaid = false;
				if (!std::exchange(bSaid, true)) {
					spdlog::warn("tan: the DSE_TanFaction faction is not in {}; tan levels are not shown to other mods", kPlugin);
				}
				return;
			}
			const auto rank = static_cast<std::int8_t>(std::lround(a_level * 100.f));
			const bool bPlayer = a_actor->IsPlayerRef();
			const auto now = a_actor->GetFactionRank(faction, bPlayer);
			if (now == rank || now < 0 && rank == 0) {
				return;
			}
			a_actor->AddToFaction(faction, rank);
			if (const auto set = a_actor->GetFactionRank(faction, bPlayer); set != rank) {
				spdlog::error("tan: {:08X}'s rank in DSE_TanFaction is {} after setting it to {}", a_actor->GetFormID(), set, rank);
			}
		}

		constexpr float kUpdateSeconds = 1.f;  // real seconds between an actor's updates
		std::unordered_map<RE::FormID, float> g_sinceUpdate;

		class Level : public DCMF_API::Resources::IGatherer
		{
		public:
			float GatherNumber(RE::TESObjectREFR* a_subject) noexcept override
			{
				auto* actor = a_subject ? a_subject->As<RE::Actor>() : nullptr;
				return actor ? tan::LevelOf(actor) : 0.f;
			}
		};

		Level g_level;
	}

	void OnMainThread(std::function<void()> a_task)
	{
		std::scoped_lock lock(g_queueLock);
		g_queue.push_back(std::move(a_task));
	}

	void Update(RE::Actor* a_actor, float a_seconds)
	{
		std::vector<std::function<void()>> tasks;
		{
			std::scoped_lock lock(g_queueLock);
			tasks.swap(g_queue);
		}
		for (auto& task : tasks) {
			task();
		}
		auto* calendar = RE::Calendar::GetSingleton();
		if (!a_actor || !calendar) {
			return;
		}
		// A compose waiting on a bake is asked again every tick, so bakes go each frame rather than each second
		const bool bPending = provider::Pending(a_actor);
		if (bPending) {
			provider::Changed(a_actor);
		}
		const float day = calendar->GetCurrentGameTime();
		const float effects = EffectSun(a_actor);
		const float sun = Sun(a_actor, calendar->GetHour(), effects);
		bool bChanged = false;
		float level = 0.f;
		// Sunbathing, sunscreen and the like as effects with our keywords, and a vampire's own rates
		const bool bVampire = IsVampire(a_actor);
		const float exposure = Multiplier(a_actor, kExposureKeyword) * (bVampire ? g_vampireExposure : 1.f);
		const float recovery = Multiplier(a_actor, kRecoveryKeyword) * (bVampire ? g_vampireRecovery : 1.f);
		{
			std::scoped_lock lock(g_lock);
			// The first update of a stretch of drawing counts at once; then once a second
			auto& since = g_sinceUpdate[a_actor->GetFormID()];
			since += a_seconds;
			if (a_seconds > 0.f && since < kUpdateSeconds) {
				return;
			}
			since = 0.f;
			auto& state = g_states[a_actor->GetFormID()];
			// A wait or a sleep counts up to a day; a jump back, a load, counts nothing
			const float hours = state.lastDay < 0.f ? 0.f : std::clamp((day - state.lastDay) * 24.f, 0.f, 24.f);
			// TODO: remove once the history is seen to record in game
			if (state.lastDay < 0.f || static_cast<int>(day * 24.f * 60.f) != static_cast<int>(state.lastDay * 24.f * 60.f)) {
				spdlog::info("tan: {:08X} read: sun {:.2f}, {:.4f} h since last, level {:.3f}, {} outfits, {} worn armors", a_actor->GetFormID(), sun, hours, LevelOf(state), state.outfits.size(), provider::Worn(a_actor).size());
			}
			state.lastDay = day;
			if (hours > 0.f) {
				// A wait or a sleep in steps of ten minutes, each in the sun of its own hour; the weather and effects are now's for all
				const auto wearing = provider::Worn(a_actor);
				const int steps = (std::max)(1, static_cast<int>(std::ceil(hours * 6.f)));
				const float step = hours / static_cast<float>(steps);
				const float start = day * 24.f - hours;
				for (int i = 0; i < steps; ++i) {
					const float stepSun = steps == 1 ? sun : Sun(a_actor, std::fmod(start + (static_cast<float>(i) + 0.5f) * step, 24.f), effects);
					// Every outfit but the one tanning now fades, and goes once faded out
					// The wear and off delays run at the faster of the tanning and fading rates, so a sped-up tan sees a change of clothes as soon
					const auto worn = stepSun > 0.f ? Counted(state, wearing, step * (std::max)(exposure, recovery)) : std::vector<RE::FormID>{};
					for (auto& outfit : state.outfits) {
						if (stepSun <= 0.f || outfit.items != worn) {
							outfit.amount -= step * recovery / g_hoursToFade;
						}
					}
					std::erase_if(state.outfits, [](const Outfit& a_outfit) { return a_outfit.amount <= 0.f; });
					if (stepSun > 0.f) {
						Record(state, std::vector<RE::FormID>(worn), stepSun * step * exposure / g_hoursToTan);
					}
				}
				bChanged = true;
			}
			level = LevelOf(state);
		}
		SetRank(a_actor, level);
		if (bChanged || !bPending && provider::Pending(a_actor)) {
			provider::Changed(a_actor);
		}
	}

	namespace
	{

		constexpr std::uint32_t kUniqueID = 'DSEX';
		constexpr std::uint32_t kLevels = 'LEVL';
		constexpr std::uint32_t kVersion = 5;  // 2 added the outfits, 3 gave each a tan amount in place of hours, 4 the pieces, 5 armors in place of addons

		void Save(SKSE::SerializationInterface* a_interface)
		{
			std::scoped_lock lock(g_lock);
			if (!a_interface->OpenRecord(kLevels, kVersion)) {
				spdlog::error("serialization: the levels' record could not be opened; nothing is saved");
				return;
			}
			const auto count = static_cast<std::uint32_t>(g_states.size());
			a_interface->WriteRecordData(count);
			for (const auto& [id, state] : g_states) {
				a_interface->WriteRecordData(id);
				a_interface->WriteRecordData(LevelOf(state));
				a_interface->WriteRecordData(state.lastDay);
				a_interface->WriteRecordData(static_cast<std::uint32_t>(state.outfits.size()));
				for (const auto& outfit : state.outfits) {
					a_interface->WriteRecordData(outfit.amount);
					a_interface->WriteRecordData(static_cast<std::uint32_t>(outfit.items.size()));
					for (const auto item : outfit.items) {
						a_interface->WriteRecordData(item);
					}
				}
				a_interface->WriteRecordData(state.bPiecesKnown);
				a_interface->WriteRecordData(static_cast<std::uint32_t>(state.pieces.size()));
				for (const auto& piece : state.pieces) {
					a_interface->WriteRecordData(piece.item);
					a_interface->WriteRecordData(piece.bCounted);
					a_interface->WriteRecordData(piece.hours);
				}
			}
		}

		void Load(SKSE::SerializationInterface* a_interface)
		{
			std::scoped_lock lock(g_lock);
			g_states.clear();
			std::uint32_t type = 0, version = 0, length = 0;
			while (a_interface->GetNextRecordInfo(type, version, length)) {
				if (type != kLevels || version < 1 || version > kVersion) {
					spdlog::warn("serialization: a record of an unknown type or version is skipped");
					continue;
				}
				std::uint32_t count = 0;
				a_interface->ReadRecordData(count);
				for (std::uint32_t i = 0; i < count; ++i) {
					RE::FormID id = 0, resolved = 0;
					State state;
					float level = 0.f;
					if (!a_interface->ReadRecordData(id) || !a_interface->ReadRecordData(level) || !a_interface->ReadRecordData(state.lastDay)) {
						spdlog::error("serialization: the levels' record ends early; {} of {} read", i, count);
						break;
					}
					std::uint32_t outfits = 0;
					bool bShort = version >= 2 && !a_interface->ReadRecordData(outfits);
					for (std::uint32_t o = 0; o < outfits && !bShort; ++o) {
						Outfit outfit;
						std::uint32_t items = 0;
						bShort = !a_interface->ReadRecordData(outfit.amount) || !a_interface->ReadRecordData(items);
						for (std::uint32_t k = 0; k < items && !bShort; ++k) {
							RE::FormID item = 0, resolvedItem = 0;
							bShort = !a_interface->ReadRecordData(item);
							if (!bShort && a_interface->ResolveFormID(item, resolvedItem)) {
								outfit.items.push_back(resolvedItem);
							}
						}
						// An outfit whose plugin is gone is kept as what is left of it
						std::ranges::sort(outfit.items);
						if (!bShort && state.outfits.size() < kOutfits) {
							state.outfits.push_back(std::move(outfit));
						}
					}
					std::uint32_t pieces = 0;
					bShort = bShort || (version >= 4 && (!a_interface->ReadRecordData(state.bPiecesKnown) || !a_interface->ReadRecordData(pieces)));
					for (std::uint32_t p = 0; p < pieces && !bShort; ++p) {
						Piece piece;
						bShort = !a_interface->ReadRecordData(piece.item) || !a_interface->ReadRecordData(piece.bCounted) || !a_interface->ReadRecordData(piece.hours);
						// A piece whose plugin is gone is dropped
						if (!bShort && a_interface->ResolveFormID(piece.item, piece.item)) {
							state.pieces.push_back(piece);
						}
					}
					if (bShort) {
						spdlog::error("serialization: the levels' record ends early in an actor's outfits or pieces; {} of {} read", i, count);
						break;
					}
					// Before 3 an outfit held hours: the level is shared out by them
					if (version < 3) {
						float total = 0.f;
						for (const auto& outfit : state.outfits) {
							total += outfit.amount;
						}
						for (auto& outfit : state.outfits) {
							outfit.amount = total > 0.f ? level * outfit.amount / total : 0.f;
						}
						std::erase_if(state.outfits, [](const Outfit& a_outfit) { return a_outfit.amount <= 0.f; });
					}
					// Before 5 outfits and pieces were armor addons, which name no armor: the actor's tan starts again
					if (version < 5 && (!state.outfits.empty() || !state.pieces.empty())) {
						spdlog::info("serialization: {:08X}'s tan was kept by armor addons, an older form; it starts again", id);
						state.outfits.clear();
						state.pieces.clear();
						state.bPiecesKnown = false;
					}
					if (a_interface->ResolveFormID(id, resolved)) {
						g_states[resolved] = state;
					}
				}
			}
			spdlog::info("serialization: {} actors' tan loaded", g_states.size());
		}

		void Revert(SKSE::SerializationInterface*)
		{
			std::scoped_lock lock(g_lock);
			g_states.clear();
		}
	}

	DCMF_API::Resources::IGatherer* Gatherer()
	{
		return &g_level;
	}

	float& HoursToTan()
	{
		return g_hoursToTan;
	}

	float& HoursToFade()
	{
		return g_hoursToFade;
	}

	float& VampireExposure()
	{
		return g_vampireExposure;
	}

	float& VampireRecovery()
	{
		return g_vampireRecovery;
	}

	float& MinWearHours()
	{
		return g_minWearHours;
	}

	float& MinOffHours()
	{
		return g_minOffHours;
	}

	float& ClearSun()
	{
		return g_clearSun;
	}

	float& CloudySun()
	{
		return g_cloudySun;
	}

	float& RainSun()
	{
		return g_rainSun;
	}

	float& SnowSun()
	{
		return g_snowSun;
	}

	float& SunriseSun()
	{
		return g_sunriseSun;
	}

	float& SunsetSun()
	{
		return g_sunsetSun;
	}

	float LevelOf(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		const auto it = g_states.find(a_actor->GetFormID());
		return it != g_states.end() ? LevelOf(it->second) : 0.f;
	}

	float SunOn(RE::Actor* a_actor)
	{
		return Sun(a_actor);
	}

	void Reset(RE::Actor* a_actor)
	{
		{
			std::scoped_lock lock(g_lock);
			auto& state = g_states[a_actor->GetFormID()];
			state.outfits.clear();
			state.pieces.clear();
			state.bPiecesKnown = false;
		}
		provider::Changed(a_actor);
	}

	std::vector<Held> HeldActors()
	{
		std::scoped_lock lock(g_lock);
		std::vector<Held> out;
		for (const auto& [actor, state] : g_states) {
			if (!state.outfits.empty()) {
				out.push_back({ actor, LevelOf(state), state.outfits.size() });
			}
		}
		std::ranges::sort(out, {}, &Held::actor);
		return out;
	}

	void Clear(RE::FormID a_actor)
	{
		if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_actor)) {
			Reset(actor);
			return;
		}
		std::scoped_lock lock(g_lock);
		g_states.erase(a_actor);
	}

	void FullTan(RE::Actor* a_actor)
	{
		{
			std::scoped_lock lock(g_lock);
			auto& state = g_states[a_actor->GetFormID()];
			for (auto& outfit : state.outfits) {
				outfit.amount = 1.f;
			}
			Record(state, Counted(state, provider::Worn(a_actor), std::numeric_limits<float>::infinity()), 1.f);
		}
		provider::Changed(a_actor);
	}

	namespace
	{
		constexpr RE::FormID kFullSelf = 0x801, kClearSelf = 0x802, kFullAimed = 0x803, kClearAimed = 0x804;
		constexpr RE::FormID kSpells[]{ 0x810, 0x811, 0x812, 0x813, 0x814, 0x815, 0x816, 0x817, 0x818, 0x819 };
		std::array<RE::FormID, 2> g_fullEffects{}, g_clearEffects{};  // the effects' runtime ids, found once at install

		// Who a tan spell lands on is tanned or cleared, on the main thread
		class SpellSink : public RE::BSTEventSink<RE::TESMagicEffectApplyEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESMagicEffectApplyEvent* a_event, RE::BSTEventSource<RE::TESMagicEffectApplyEvent>*) override
			{
				if (!a_event || !a_event->target || !a_event->magicEffect) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const bool bFull = std::ranges::contains(g_fullEffects, a_event->magicEffect);
				const bool bClear = std::ranges::contains(g_clearEffects, a_event->magicEffect);
				if (!bFull && !bClear) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto handle = a_event->target->GetHandle();
				OnMainThread([handle, bFull] {
					const auto target = handle.get();
					auto* actor = target ? target->As<RE::Actor>() : nullptr;
					if (!actor) {
						return;
					}
					spdlog::info("spells: {:08X} {}", actor->GetFormID(), bFull ? "fully tanned" : "cleared");
					bFull ? FullTan(actor) : Reset(actor);
				});
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		SpellSink g_spellSink;
	}

	void InstallSpells()
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		if (!handler || !handler->LookupModByName(kPlugin)) {
			spdlog::warn("spells: {} is not loaded; there are no tan spells", kPlugin);
			return;
		}
		for (std::size_t i = 0; i < g_keywords.size(); ++i) {
			const auto local = kExposureKeyword + static_cast<RE::FormID>(i);
			g_keywords[i] = handler->LookupForm<RE::BGSKeyword>(local, kPlugin);
			if (!g_keywords[i]) {
				spdlog::warn("spells: the keyword {:03X} is not in {}; effects carrying it do nothing", local, kPlugin);
			}
		}
		const auto effect = [&](RE::FormID a_local) -> RE::FormID {
			if (const auto* form = handler->LookupForm<RE::EffectSetting>(a_local, kPlugin)) {
				return form->GetFormID();
			}
			spdlog::warn("spells: the effect {:03X} is not in {}; it does nothing", a_local, kPlugin);
			return 0;
		};
		g_fullEffects = { effect(kFullSelf), effect(kFullAimed) };
		g_clearEffects = { effect(kClearSelf), effect(kClearAimed) };
		RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink(&g_spellSink);
	}

	void StockShops()
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		if (!handler || !handler->LookupModByName(kPlugin)) {
			spdlog::warn("shops: {} is not loaded; no shop sells the potions", kPlugin);
			return;
		}
		// Skyrim.esm's merchant chests: Arcadia, Hag's Cure, Elgrim, Angeline, White Phial; Belethor, Arnleif, Pawned Prawn, Sadri, Bits and Pieces
		constexpr RE::FormID kApothecaries[] = { 0x0009CD45, 0x0009E0D7, 0x000A31AE, 0x000A6C05, 0x000AF632 };
		constexpr RE::FormID kGeneralGoods[] = { 0x0009CAF8, 0x0009E0D9, 0x000A29AD, 0x000A3F10, 0x000A6C06 };
		// (local id, count): sunscreen, tanning oil, instant tan, clear tan
		constexpr std::pair<RE::FormID, std::int32_t> kApothecaryStock[] = { { 0x830, 3 }, { 0x831, 3 }, { 0x832, 1 }, { 0x833, 1 } };
		constexpr std::pair<RE::FormID, std::int32_t> kGeneralStock[] = { { 0x830, 2 }, { 0x831, 2 } };
		const auto stock = [&](std::span<const RE::FormID> a_chests, std::span<const std::pair<RE::FormID, std::int32_t>> a_items) {
			for (const auto chestID : a_chests) {
				auto* chest = RE::TESForm::LookupByID<RE::TESObjectCONT>(chestID);
				if (!chest) {
					spdlog::warn("shops: the chest {:08X} is not in the game", chestID);
					continue;
				}
				for (const auto& [id, count] : a_items) {
					auto* item = handler->LookupForm<RE::AlchemyItem>(id, kPlugin);
					if (!item) {
						spdlog::warn("shops: {:03X} is not in {}", id, kPlugin);
						continue;
					}
					chest->AddObjectToContainer(item, count, nullptr);
				}
			}
		};
		stock(kApothecaries, kApothecaryStock);
		stock(kGeneralGoods, kGeneralStock);
	}

	void GiveSpells(RE::Actor* a_actor)
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		for (const auto id : kSpells) {
			auto* spell = handler ? handler->LookupForm<RE::SpellItem>(id, kPlugin) : nullptr;
			if (!spell) {
				spdlog::warn("spells: {:03X} is not in {}; is the plugin enabled?", id, kPlugin);
				continue;
			}
			a_actor->AddSpell(spell);
		}
	}

	std::vector<Outfit> OutfitsOf(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		const auto it = g_states.find(a_actor->GetFormID());
		return it != g_states.end() ? it->second.outfits : std::vector<Outfit>{};
	}

	void InstallSerialization()
	{
		auto* serialization = SKSE::GetSerializationInterface();
		serialization->SetUniqueID(kUniqueID);
		serialization->SetSaveCallback(Save);
		serialization->SetLoadCallback(Load);
		serialization->SetRevertCallback(Revert);
	}
}
