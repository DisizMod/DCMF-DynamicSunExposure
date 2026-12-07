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

#include "API/DCMF-ResourcesAPI.h"
#include "Bake.h"
#include "Log.h"
#include "Provider.h"
#include "Settings.h"
#include "Tan.h"

namespace
{
	void RegisterWithDCMF()
	{
		auto* api = DCMF_API::Resources::GetAPI();
		if (!api) {
			spdlog::error("DCMF is not loaded, or its resources interface is older than 2; there is no tan");
			return;
		}
		DCMF_API::Resources::ResourceInfo info;
		info.key = dse::tan::kLevelKey;
		info.displayName = "Tan level";
		info.description = "How tanned the actor is, from 0 (never in the sun) to 1 (fully tanned).";
		info.type = DCMF_API::Resources::ValueType::Number;
		info.scope = DCMF_API::Resources::Scope::Actor;
		info.refresh = DCMF_API::Resources::Refresh::Interval;
		info.intervalSeconds = 1.f;
		info.bFeed = true;
		if (const auto result = api->RegisterResource(info, dse::tan::Gatherer()); result != DCMF_API::Resources::APIResult::OK) {
			spdlog::error("DCMF refused the {} resource (result {})", dse::tan::kLevelKey, static_cast<int>(result));
		}
		if (const auto result = api->RegisterTextureProvider(dse::provider::kSkinName, dse::provider::GetSkin()); result != DCMF_API::Resources::APIResult::OK) {
			spdlog::error("DCMF refused the {} texture provider (result {})", dse::provider::kSkinName, static_cast<int>(result));
		}
		if (const auto result = api->RegisterTextureProvider(dse::provider::kSkinNormalName, dse::provider::GetSkinNormal()); result != DCMF_API::Resources::APIResult::OK) {
			spdlog::error("DCMF refused the {} texture provider (result {})", dse::provider::kSkinNormalName, static_cast<int>(result));
		}
		DCMF_API::Resources::ChannelInfo tint;
		tint.key = dse::provider::kTintKey;
		tint.label = "Tan tint";
		tint.description = "The skin tone tanned skin takes in the skin version, as the actor's own tone colours the rest; the actor's own tone shows no tan.";
		tint.type = DCMF_API::Resources::ChannelType::Colour;
		if (const auto result = api->RegisterChannel(tint, dse::provider::GetTintListener()); result != DCMF_API::Resources::APIResult::OK) {
			spdlog::error("DCMF refused the {} channel (result {})", dse::provider::kTintKey, static_cast<int>(result));
		}
		DCMF_API::Resources::ChannelInfo darkness;
		darkness.key = dse::provider::kDarknessKey;
		darkness.label = "Tan darkness";
		darkness.description = "Darkens the tan's tone further: 0 leaves it, 1 takes it to black.";
		darkness.type = DCMF_API::Resources::ChannelType::Number;
		if (const auto result = api->RegisterChannel(darkness, dse::provider::GetTintListener()); result != DCMF_API::Resources::APIResult::OK) {
			spdlog::error("DCMF refused the {} channel (result {})", dse::provider::kDarknessKey, static_cast<int>(result));
		}
		dse::settings::Register(api);
		spdlog::info("registered with DCMF");
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (a_message && a_message->type == SKSE::MessagingInterface::kDataLoaded) {
			dse::provider::LoadBlacklist();
			RegisterWithDCMF();
			dse::bake::Ready();
			dse::tan::InstallSpells();
			dse::tan::StockShops();
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	dse::SetupLog();

	const auto version = REL::Module::get().version();
	spdlog::info("DynamicSunExposure " DSE_VERSION " loading against runtime {}.{}.{}.{}", version[0], version[1], version[2], version[3]);

	if (REL::Module::IsVR()) {
		spdlog::critical("DynamicSunExposure runs on Skyrim SE and AE, not VR, and is refusing to load");
		return false;
	}

	SKSE::Init(a_skse);
	dse::tan::InstallSerialization();

	if (const auto* messaging = SKSE::GetMessagingInterface(); !messaging || !messaging->RegisterListener(OnMessage)) {
		spdlog::error("failed to register the messaging listener");
		return false;
	}

	spdlog::info("DynamicSunExposure loaded");
	return true;
}
