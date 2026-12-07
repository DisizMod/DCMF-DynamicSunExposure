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

#pragma once

#include "API/DCMF-ResourcesAPI.h"

namespace dse::tan
{
	// The tan one outfit left, by its worn armors (sorted): 0 to 1, its mask's strength in the tan
	struct Outfit
	{
		std::vector<RE::FormID> items;
		float amount = 0.f;
	};

	// The feed DCMF's channels are driven by: how tanned an actor's most tanned skin is, the outfits' amounts summed, 0 to 1
	constexpr const char* kLevelKey = "dynamicsunexposure.level";

	// How DCMF reads the level, for the actors something reads it for
	DCMF_API::Resources::IGatherer* Gatherer();

	// Every DCMF tick for an actor drawing the tan, acted on once a second: the outfit worn tans in daylight outdoors,
	// every other outfit fades, and all fade out of it
	void Update(RE::Actor* a_actor, float a_seconds);

	// Run at the next Update, on the thread the game draws from: anything that bakes or composes
	void OnMainThread(std::function<void()> a_task);

	// Every actor's level kept in the SKSE co-save
	void InstallSerialization();

	// For the test menu: game hours in full sun from none to fully tanned, and from fully tanned to none (not saved),
	// an actor's level, the sun on it now
	float& HoursToTan();
	float& HoursToFade();

	// A vampire's tanning and fading rates, times the effects' (DynamicSunExposure.esp's DSE_SunExposureMult and
	// DSE_TanRecoveryMult keywords, any effect's magnitude multiplying in)
	float& VampireExposure();
	float& VampireRecovery();

	// Game hours in the sun a piece must be worn before its line starts, and off before the skin under it tans
	float& MinWearHours();
	float& MinOffHours();

	// The sun reaching the skin outdoors by day in clear, cloudy, rainy and snowy weather
	float& ClearSun();
	float& CloudySun();
	float& RainSun();
	float& SnowSun();

	// The sun's share while the climate's sun rises and while it sets
	float& SunriseSun();
	float& SunsetSun();
	float LevelOf(RE::Actor* a_actor);
	float SunOn(RE::Actor* a_actor);

	// The outfits an actor's tan is left from, at most kOutfits; each outfit's amount is its mask's strength in the tan
	constexpr std::size_t kOutfits = 8;
	std::vector<Outfit> OutfitsOf(RE::Actor* a_actor);

	// For the test menu: no tan and no outfits, as if the actor had never been in the sun
	void Reset(RE::Actor* a_actor);

	// Every actor with a tan: its form id, its level and how many outfits it is left from
	struct Held
	{
		RE::FormID actor = 0;
		float level = 0.f;
		std::size_t outfits = 0;
	};
	std::vector<Held> HeldActors();

	// Main thread: an actor's tan cleared by form id, as Reset does; one not loaded is only forgotten
	void Clear(RE::FormID a_actor);

	// Every outfit the tan remembers, and the one worn, at full tan
	void FullTan(RE::Actor* a_actor);

	// DynamicSunExposure.esp's spells: full and clear, on oneself and aimed; listened for once the game's data is loaded
	void InstallSpells();
	void GiveSpells(RE::Actor* a_actor);

	// DynamicSunExposure.esp's potions added to the five cities' apothecary and general goods chests, once the game's data is loaded
	void StockShops();
}
