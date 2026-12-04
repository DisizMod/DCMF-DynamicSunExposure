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

namespace dse::provider
{
	// The skin version, for a skin set's diffuse: the skin under it with the tan in it, tinted by the tanTint channel:
	// "provider:dynamicsunexposure-skin-tan"
	constexpr const char* kSkinName = "dynamicsunexposure-skin-tan";
	DCMF_API::Resources::ITextureProvider* GetSkin();

	// The skin normal version, for a skin set's normal map: the skin's own with a vampire's burn in it, as deep as the tan, in
	// model or tangent space as its shapes read it: "provider:dynamicsunexposure-skin-normal-vampire"
	constexpr const char* kSkinNormalName = "dynamicsunexposure-skin-normal-vampire";
	DCMF_API::Resources::ITextureProvider* GetSkinNormal();

	// The channel the skin version's tint comes from, and what is told when it moves
	constexpr const char* kTintKey = "tanTint";
	constexpr const char* kDarknessKey = "tanDarkness";
	DCMF_API::Resources::IChannelListener* GetTintListener();

	// The armors an actor wears now, sorted: what an outfit is known by, the skin's included; a blacklisted one is left out
	std::vector<RE::FormID> Worn(RE::Actor* a_actor);

	// The armors the DynamicSunExposure folder's *.blacklist.json files name, which count as not worn
	void LoadBlacklist();

	// The armors an actor wears, each with whether it is blacklisted
	std::vector<std::pair<RE::TESObjectARMO*, bool>> WornArmors(RE::Actor* a_actor);

	// An armor blacklisted from now, and added to custom.blacklist.json
	void Blacklist(RE::FormID a_armor);

	// The actor's outfits' sun time moved: its tan is blended again when the shares moved enough
	void Changed(RE::Actor* a_actor);

	// A tan of the actor waits to be drawn, for a bake a later frame does
	bool Pending(RE::Actor* a_actor);

	// For the test menu: the actor's tan textures the skin versions read, by skin, and every mask baked again from the files
	std::vector<std::pair<std::string, ID3D11ShaderResourceView*>> Preview(RE::Actor* a_actor);
	// The actor's tan texture saved as a DDS beside the log; the file's path, or why not
	std::string Dump(RE::Actor* a_actor);
	void Rebake(RE::Actor* a_actor);
	// Milliseconds of baking a frame; a frame's first bake always goes
	float& BakeBudget();
	// Armor pieces' masks kept past the outfits made from them
	std::size_t& MasksKept();
}
