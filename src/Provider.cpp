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

#include "Provider.h"

#include "Bake.h"
#include "Mesh.h"
#include "Tan.h"

#include <unordered_set>
#include <ScreenGrab.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <unordered_map>
#include <wrl/client.h>

namespace dse::provider
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using Feature = RE::BSShaderMaterial::Feature;

		struct Target
		{
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<ID3D11RenderTargetView> target;
			ComPtr<ID3D11ShaderResourceView> view;
		};

		// One armor piece's exposure on one body, or the naked body's
		struct Mask
		{
			std::string key;  // the body, the skin texture it is painted for, and the piece's addon
			Target gpu;
			Target gradient;  // a burn's only: its height's gradient in model space
			std::uint64_t lastUsed = 0;
		};

		// One actor's tan, the outfits' masks blended by their sun time, and the engine texture DCMF is handed for it
		struct Tan
		{
			RE::FormID actor = 0;
			Target gpu;
			RE::NiPointer<RE::NiSourceTexture> engine;
			Target retired;    // the texture before the last resize, kept while the render thread may still hold it
			std::string skin;  // the diffuse of the skin shapes it is painted for
			std::string uv;    // the UV layout DCMF asks it for, which its masks are kept by
			bool bHead = false;   // painted on the face head part, else on the naked skin and the outfit's skin pieces
			bool bLarge = false;  // the body's own skin, at the masks' size; the rest at the small size
			std::vector<std::pair<std::string, float>> composed;  // the masks and weights it holds; empty until first blended
			bool bComposed = false;
			RE::NiPointer<RE::NiSourceTexture> skinDiffuse;  // the skin's own diffuse, under the tan in its colour
			std::vector<Mask> outfits;  // each remembered outfit's pieces' masks as one, keyed by the pieces' keys
			std::uint64_t composeCount = 0;  // bumped by each blend, so the skin version knows to follow
		};

		// The skin version of one actor's tan: a skin set's map, the skin under it with the tan in it, tinted by the tanTint channel
		struct SkinTan
		{
			RE::FormID actor = 0;
			std::string skin;
			bool bHead = false;
			Target gpu;
			RE::NiPointer<RE::NiSourceTexture> engine;
			RE::NiPointer<RE::NiSourceTexture> under;  // the skin it is made from, as DCMF handed it
			RE::NiPointer<RE::NiSourceTexture> held;   // the tan it reads, held so no other actor takes it over
			std::array<float, 3> tint{ 1.f, 1.f, 1.f };
			std::array<float, 3> tone{ 1.f, 1.f, 1.f };
			std::uint64_t composeCount = 0;
			bool bBlended = false;
			std::uint64_t underVersion = 0;    // what DCMF says the skin under it is at
			std::uint64_t blendedVersion = 0;  // and what it was at when last blended
			bool bNormal = false;      // the burn in the skin's normal map, not the tan in its diffuse
			bool bModelSpace = false;  // the normal map's shapes read it in model space
		};

		std::size_t g_masksKept = 32;  // pieces' masks, only baked into a new outfit's
		constexpr std::size_t kBurnsKept = 8;

		std::mutex g_lock;  // the menu reads from the render thread
		std::vector<Mask> g_masks;
		std::vector<Mask> g_burns;  // the burn's slopes per skin, keyed by its models and skin texture
		std::vector<Tan> g_tans;
		std::vector<SkinTan> g_skinTans;
		std::uint64_t g_use = 0;
		std::vector<RE::FormID> g_blacklist;  // armors that count as not worn, sorted
		std::mutex g_blacklistLock;            // DCMF's menu adds to it
		constexpr const char* kBlacklistFolder = "Data/SKSE/Plugins/DCMF/DynamicSunExposure";
		std::uint64_t g_held = 0;  // masks used past this are held by the compose under way and not taken over

		// Bakes up to the budget a frame: a load spreads its bakes over frames, what waits is asked again, rather than one frame stalling.
		// An allowance refilled at the budget each kFrame of time pays for each bake, so a long bake is paid off before the next goes
		constexpr float kFrameMs = 20.f;
		std::chrono::steady_clock::time_point g_refilled;
		float g_allowanceMs = 0.f;  // a bake goes while it is above zero, however long it then takes
		float g_budgetMs = 4.f;
		bool g_bDeferred = false;  // the last compose waits for a bake a later frame does; not an error

		bool MayBake()
		{
			const auto now = std::chrono::steady_clock::now();
			const float elapsedMs = std::chrono::duration<float, std::milli>(now - g_refilled).count();
			g_allowanceMs = (std::min)(g_budgetMs, g_allowanceMs + g_budgetMs * elapsedMs / kFrameMs);
			g_refilled = now;
			if (!bake::Ready() || g_allowanceMs <= 0.f) {
				g_bDeferred = true;
				return false;
			}
			return true;
		}

		float MsSince(std::chrono::steady_clock::time_point a_start)
		{
			return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - a_start).count();
		}

		bool IsSkin(RE::BSLightingShaderMaterialBase* a_material)
		{
			const auto feature = a_material->GetFeature();
			return feature == Feature::kFaceGenRGBTint || feature == Feature::kFaceGen;
		}

		// A texture path lower case with backslashes, under textures, so paths compare
		std::string Normal(const char* a_path)
		{
			std::string out = a_path ? a_path : "";
			std::ranges::replace(out, '/', '\\');
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			// A file names it under textures, a loaded shape not always
			for (const std::string_view prefix : { "data\\", "textures\\" }) {
				if (out.starts_with(prefix)) {
					out.erase(0, prefix.size());
				}
			}
			return out;
		}

		// A material's diffuse path, as Normal has it
		std::string DiffuseOf(RE::BSLightingShaderMaterialBase* a_material)
		{
			return Normal(a_material && a_material->textureSet ? a_material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr);
		}

		RE::SEX SexOf(RE::Actor* a_actor)
		{
			auto* base = a_actor->GetActorBase();
			return base && base->GetSex() == RE::SEX::kFemale ? RE::SEX::kFemale : RE::SEX::kMale;
		}

		// An addon's model for a sex, the other sex's when it has none, as the game does
		std::string ModelOf(RE::TESObjectARMA* a_addon, RE::SEX a_sex)
		{
			const auto* model = a_addon->bipedModels[a_sex].model.c_str();
			if (!model || !*model) {
				model = a_addon->bipedModels[a_sex == RE::SEX::kFemale ? RE::SEX::kMale : RE::SEX::kFemale].model.c_str();
			}
			return model ? model : "";
		}

		// The texture swaps that go with the model ModelOf picks
		const RE::TESModelTextureSwap& SwapsOf(RE::TESObjectARMA* a_addon, RE::SEX a_sex)
		{
			const auto* model = a_addon->bipedModels[a_sex].model.c_str();
			return model && *model ? a_addon->bipedModels[a_sex] : a_addon->bipedModels[a_sex == RE::SEX::kFemale ? RE::SEX::kMale : RE::SEX::kFemale];
		}

		// The engine texture over our GPU texture. The engine has no constructor to call, so it is built as DCMF builds an
		// alpha property; it is never let go, since its destructor would unlink it from a texture list it was never put on
		RE::NiPointer<RE::NiSourceTexture> Wrap(ID3D11Texture2D* a_texture, ID3D11ShaderResourceView* a_view, std::uint32_t a_side)
		{
			auto* engine = static_cast<RE::NiSourceTexture*>(RE::malloc(sizeof(RE::NiSourceTexture)));
			auto* renderer = static_cast<RE::BSGraphics::Texture*>(RE::malloc(sizeof(RE::BSGraphics::Texture)));
			if (!engine || !renderer) {
				return nullptr;
			}
			std::memset(static_cast<void*>(engine), 0, sizeof(RE::NiSourceTexture));
			std::memset(static_cast<void*>(renderer), 0, sizeof(RE::BSGraphics::Texture));
			if (!SKSE::stl::emplace_vtable(engine)) {
				return nullptr;
			}
			a_texture->AddRef();
			a_view->AddRef();
			renderer->texture = reinterpret_cast<REX::W32::ID3D11Resource*>(a_texture);
			renderer->resourceView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_view);
			renderer->width = static_cast<std::uint16_t>(a_side);
			renderer->height = static_cast<std::uint16_t>(a_side);
			D3D11_TEXTURE2D_DESC desc{};
			a_texture->GetDesc(&desc);
			renderer->mips = static_cast<std::uint8_t>(desc.MipLevels);
			renderer->refCount = 1;
			engine->rendererTexture = renderer;
			engine->name = "DynamicSunExposure";
			return RE::NiPointer(engine);
		}

		// The tan's, burn's and skin versions' format: BC7 with every mip, as the skin textures they go over
		DXGI_FORMAT TanFormat()
		{
			return DXGI_FORMAT_BC7_UNORM;
		}

		bool Create(Target& a_out, std::uint32_t a_side, DXGI_FORMAT a_format = TanFormat())
		{
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
			// A packed texture is copied into, never drawn into
			const bool bTarget = a_format != DXGI_FORMAT_BC4_UNORM && a_format != DXGI_FORMAT_BC7_UNORM;
			// What the game draws gets every mip; the masks only ever read their first
			const UINT mips = a_format == TanFormat() ? 0 : 1;
			const D3D11_TEXTURE2D_DESC desc{ a_side, a_side, mips, 1, a_format,{ 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | (bTarget ? D3D11_BIND_RENDER_TARGET : 0u), 0, 0 };
			a_out.target.Reset();
			return device && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &a_out.texture)) && (!bTarget || SUCCEEDED(device->CreateRenderTargetView(a_out.texture.Get(), nullptr, &a_out.target))) &&
			       SUCCEEDED(device->CreateShaderResourceView(a_out.texture.Get(), nullptr, &a_out.view));
		}

		std::uint32_t SideOf(const Target& a_target)
		{
			D3D11_TEXTURE2D_DESC desc{};
			if (a_target.texture) {
				a_target.texture->GetDesc(&desc);
			}
			return desc.Width;
		}

		DXGI_FORMAT FormatOf(const Target& a_target)
		{
			D3D11_TEXTURE2D_DESC desc{};
			if (a_target.texture) {
				a_target.texture->GetDesc(&desc);
			}
			return desc.Format;
		}

		// What a tan is painted on, read from files: the face's model, or a part's naked skin
		struct Receiver
		{
			bool bHead = false;
			std::vector<std::string> models;
			std::string key;  // what is baked on it is kept by
		};

		// The face head part the actor shows, its race's when it has none of its own
		std::string FaceModel(RE::Actor* a_actor)
		{
			auto* base = a_actor->GetActorBase();
			auto* part = base ? base->GetCurrentHeadPartByType(RE::BGSHeadPart::HeadPartType::kFace) : nullptr;
			const char* model = part ? part->GetModel() : nullptr;
			return model ? model : "";
		}

		// The biped slot a part's skin is worn in
		RE::BIPED_OBJECT SlotOf(std::string_view a_part)
		{
			return a_part == "Hands" ? RE::BIPED_OBJECT::kHands : a_part == "Feet" ? RE::BIPED_OBJECT::kFeet : a_part == "Penis" ? RE::BIPED_OBJECT::kModPelvisSecondary : RE::BIPED_OBJECT::kBody;
		}

		// A part's skin: the shapes the actor wears in the part's biped slot whose shader takes its skin tone, the mark the engine
		// gives its skin, whether the slot holds the naked skin or an armor's bare skin; they wear one texture, read one way
		struct Skin
		{
			std::vector<RE::NiPointer<RE::BSGeometry>> shapes;
			std::string diffuse;
			bool bModelSpace = false;
		};

		bool SkinOf(RE::Actor* a_actor, std::string_view a_part, Skin& a_out, std::string& a_error)
		{
			const auto& biped = a_actor->GetCurrentBiped();
			auto* clone = biped ? biped->objects[SlotOf(a_part)].partClone.get() : nullptr;
			if (!clone) {
				a_error = std::format("nothing is worn in the {} slot", a_part);
				return false;
			}
			std::string mixed;
			RE::BSVisit::TraverseScenegraphGeometries(clone, [&](RE::BSGeometry* a_geometry) {
				auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
				auto* material = shader ? static_cast<RE::BSLightingShaderMaterialBase*>(shader->material) : nullptr;
				if (!material || !shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFaceGenRGBTint)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const auto diffuse = DiffuseOf(material);
				const bool bModelSpace = shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);
				if (a_out.shapes.empty()) {
					a_out.diffuse = diffuse;
					a_out.bModelSpace = bModelSpace;
				} else if (diffuse != a_out.diffuse || bModelSpace != a_out.bModelSpace) {
					mixed = std::format("'{}' wears '{}' ({} space) where '{}' wears '{}' ({} space)", a_geometry->name.c_str(), diffuse, bModelSpace ? "model" : "tangent",
						a_out.shapes.front()->name.c_str(), a_out.diffuse, a_out.bModelSpace ? "model" : "tangent");
				}
				a_out.shapes.push_back(RE::NiPointer(a_geometry));
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (a_out.shapes.empty()) {
				a_error = std::format("no shape worn in the {} slot takes the skin tone", a_part);
				return false;
			}
			if (!mixed.empty()) {
				a_error = std::format("the {} slot's skin shapes do not wear one texture: {}", a_part, mixed);
				return false;
			}
			return true;
		}

		// The heavy weight's file of a model the engine blends from two: baked at one weight, the line falls where it does at any
		std::string HeavyOf(std::string a_model)
		{
			if (a_model.size() >= 6 && _strnicmp(a_model.c_str() + a_model.size() - 6, "_0.nif", 6) == 0) {
				a_model[a_model.size() - 5] = '1';
			}
			return a_model;
		}

		// The model of a part's naked skin as the engine picks it: the addon covering the part's slot of the actor's skin, its
		// race's when it has none; a slot no skin covers, as slot 52, from what is worn in it
		std::string NakedModel(RE::Actor* a_actor, std::string_view a_part, std::string& a_error)
		{
			auto* base = a_actor->GetActorBase();
			auto* race = a_actor->GetRace();
			auto* skin = base && base->skin ? base->skin : race ? race->skin : nullptr;
			const auto slot = SlotOf(a_part);
			const auto flag = static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << std::to_underlying(slot));
			RE::TESObjectARMA* addon = nullptr;
			if (skin) {
				for (auto* one : skin->armorAddons) {
					if (one && one->IsValidRace(race) && one->HasPartOf(flag)) {
						addon = one;
						break;
					}
				}
			}
			if (!addon) {
				const auto& biped = a_actor->GetCurrentBiped();
				addon = biped ? biped->objects[slot].addon : nullptr;
			}
			const auto model = addon ? ModelOf(addon, SexOf(a_actor)) : std::string{};
			if (model.empty()) {
				a_error = std::format("no naked skin model for the {} slot", a_part);
				return {};
			}
			return HeavyOf(model);
		}

		// What a tan is painted on: the face's model, or the part's naked skin, kept by the UV layout so nothing worn or morphed moves it
		bool ReceiverOf(RE::Actor* a_actor, bool a_bHead, std::string_view a_part, std::string_view a_uv, Receiver& a_out, std::string& a_error)
		{
			a_out = Receiver{ .bHead = a_bHead };
			if (a_bHead) {
				auto model = FaceModel(a_actor);
				if (model.empty()) {
					a_error = "no face head part for the actor";
					return false;
				}
				a_out.key = "head|" + model;
				a_out.models.push_back(std::move(model));
				return true;
			}
			auto model = NakedModel(a_actor, a_part, a_error);
			if (model.empty()) {
				return false;
			}
			a_out.key = std::format("skin|{}|{}", a_part, a_uv);
			a_out.models.push_back(std::move(model));
			// The feet wear the body's texture and take its maps: the body's tan is painted on them too
			if (a_part == "Body") {
				std::string feetError;
				if (auto feet = NakedModel(a_actor, "Feet", feetError); !feet.empty() && feet != a_out.models.front()) {
					a_out.models.push_back(std::move(feet));
				}
			}
			return true;
		}

		// What a receiver's models are as triangles: their skin shapes as the files have them
		bool Receive(const Receiver& a_receiver, std::vector<mesh::Mesh>& a_out, std::string& a_error)
		{
			for (const auto& model : a_receiver.models) {
				RE::NiPointer<RE::NiNode> root;
				if (RE::BSModelDB::Demand(model.c_str(), root, RE::BSModelDB::DBTraits::ArgsType{}) != RE::BSResource::ErrorCode::kNone || !root) {
					a_error = std::format("the skin model '{}' would not load", model);
					return false;
				}
				// A part's skin is what takes the skin tone, as the engine marks it: 3BA's genitals, with their own texture, do not
				mesh::Gather(root.get(), [&](RE::BSGeometry* a_geometry, RE::BSLightingShaderMaterialBase* a_material) {
					if (a_receiver.bHead) {
						return IsSkin(a_material);
					}
					auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
					return shader && shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFaceGenRGBTint);
				}, a_out);
			}
			if (a_out.empty()) {
				a_error = std::format("nothing to paint for '{}'", a_receiver.key);
				return false;
			}
			return true;
		}

		std::string MaskKey(const Receiver& a_receiver, const std::vector<RE::FormID>& a_items)
		{
			std::string key = a_receiver.key;
			for (const auto id : a_items) {
				key += std::format("|{:08X}", id);
			}
			return key;
		}

		// One piece's mask on a skin (none: the naked body's), baked from the files when it is not kept; the least lately used goes past g_masksKept
		Mask* MaskFor(RE::Actor* a_actor, const Receiver& a_receiver, RE::SEX a_sex, const std::vector<RE::FormID>& a_items, std::uint32_t a_side, std::string& a_error)
		{
			auto key = MaskKey(a_receiver, a_items);
			if (const auto it = std::ranges::find(g_masks, key, &Mask::key); it != g_masks.end()) {
				if (SideOf(it->gpu) == a_side) {
					it->lastUsed = ++g_use;
					return &*it;
				}
				// Baked at another size: the slot goes first and is baked again
				it->key.clear();
				it->lastUsed = 0;
			}
			if (!MayBake()) {
				return nullptr;
			}
			const auto started = std::chrono::steady_clock::now();

			std::vector<mesh::Mesh> receiver, casters;
			if (!Receive(a_receiver, receiver, a_error)) {
				return nullptr;
			}

			// What casts: every shape but skin of the addons each worn armor gives the actor's race, as the files have them at the
			// heavy weight, as its skin is
			auto* race = a_actor->GetRace();
			std::vector<RE::TESObjectARMA*> addons;
			for (const auto id : a_items) {
				if (auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id)) {
					for (auto* addon : armor->armorAddons) {
						if (addon && addon->IsValidRace(race)) {
							addons.push_back(addon);
						}
					}
				}
			}
			for (auto* addon : addons) {
				const auto id = addon->GetFormID();
				const auto model = HeavyOf(ModelOf(addon, a_sex));
				RE::NiPointer<RE::NiNode> root;
				if (model.empty() || RE::BSModelDB::Demand(model.c_str(), root, RE::BSModelDB::DBTraits::ArgsType{}) != RE::BSResource::ErrorCode::kNone || !root) {
					spdlog::warn("provider: the addon {:08X}'s model '{}' would not load; it casts nothing", id, model);
					continue;
				}
				const auto& swaps = SwapsOf(addon, a_sex);
				mesh::Gather(root.get(), [](RE::BSGeometry*, RE::BSLightingShaderMaterialBase* a_material) { return !IsSkin(a_material); }, casters,
					[&](RE::BSGeometry* a_geometry) -> RE::BSTextureSet* {
						for (std::uint32_t i = 0; i < swaps.numAlternateTextures; ++i) {
							const auto& swap = swaps.alternateTextures[i];
							if (swap.textureSet && a_geometry->name == swap.name3D) {
								return swap.textureSet;
							}
						}
						return nullptr;
					});
			}

			Mask* mask = nullptr;
			const auto oldest = std::ranges::min_element(g_masks, {}, &Mask::lastUsed);
			if (g_masks.size() >= g_masksKept && oldest->lastUsed <= g_held) {
				mask = &*oldest;
				if (SideOf(mask->gpu) != a_side && !Create(mask->gpu, a_side, DXGI_FORMAT_BC4_UNORM)) {
					a_error = "a mask texture could not be created";
					return nullptr;
				}
			} else {
				Mask fresh;
				if (!Create(fresh.gpu, a_side, DXGI_FORMAT_BC4_UNORM)) {
					a_error = "a mask texture could not be created";
					return nullptr;
				}
				g_masks.push_back(std::move(fresh));
				mask = &g_masks.back();
			}
			mask->key.clear();
			const float modelsMs = MsSince(started);
			const auto baking = std::chrono::steady_clock::now();
			const bool bBaked = bake::Exposure(receiver, casters, mask->gpu.texture.Get(), a_error);
			g_allowanceMs -= MsSince(started);
			if (!bBaked) {
				return nullptr;
			}
			mask->key = std::move(key);
			mask->lastUsed = ++g_use;
			spdlog::info("provider: baked '{}' under {} armor shapes in {:.0f} ms (models {:.0f}, bake {:.0f}); {} masks kept", mask->key, casters.size(), MsSince(started), modelsMs, MsSince(baking), g_masks.size());
			return mask;
		}

		std::uint32_t SideFor(const Tan& a_tan)
		{
			return a_tan.bLarge ? bake::Size() : a_tan.bHead ? bake::HeadSize() : bake::SmallSize();
		}

		// The actor's tan for one skin texture; one no skin version holds any more is taken over
		Tan* TanFor(RE::Actor* a_actor, const std::string& a_skin, bool a_bHead, bool a_bLarge, std::string& a_error)
		{
			const auto id = a_actor->GetFormID();
			if (const auto it = std::ranges::find_if(g_tans, [&](const Tan& a_tan) { return a_tan.actor == id && a_tan.skin == a_skin && a_tan.bHead == a_bHead; }); it != g_tans.end()) {
				return &*it;
			}
			for (auto& tan : g_tans) {
				if (tan.engine->GetRefCount() == 1) {
					// TODO: temporary, for the tan that goes missing in game
					spdlog::info("tan: {:08X} '{}'{} takes over the unheld tan of {:08X} '{}'{}", id, a_skin, a_bHead ? " (head)" : "", tan.actor, tan.skin, tan.bHead ? " (head)" : "");
					tan.actor = id;
					tan.skin = a_skin;
					tan.bHead = a_bHead;
					tan.bLarge = a_bLarge;
					tan.composed.clear();
					tan.bComposed = false;
					tan.outfits.clear();
					return &tan;
				}
			}
			Tan tan;
			tan.actor = id;
			tan.skin = a_skin;
			tan.bHead = a_bHead;
			tan.bLarge = a_bLarge;
			if (!Create(tan.gpu, SideFor(tan)) || !(tan.engine = Wrap(tan.gpu.texture.Get(), tan.gpu.view.Get(), SideFor(tan)))) {
				a_error = "a tan texture could not be created";
				return nullptr;
			}
			spdlog::info("tan: {:08X} '{}'{} gets a new tan texture, {} in all", id, a_skin, a_bHead ? " (head)" : "", g_tans.size() + 1);  // TODO: temporary
			g_tans.push_back(std::move(tan));
			return &g_tans.back();
		}

		// A new texture of a_side under an engine texture DCMF holds; the old one is kept while the render thread may still hold it
		bool Swap(RE::NiSourceTexture* a_engine, Target& a_gpu, Target& a_retired, std::uint32_t a_side)
		{
			Target fresh;
			auto* renderer = a_engine->rendererTexture;
			if (!renderer || !Create(fresh, a_side)) {
				return false;
			}
			fresh.texture->AddRef();
			fresh.view->AddRef();
			auto* oldTexture = reinterpret_cast<IUnknown*>(renderer->texture);
			auto* oldView = reinterpret_cast<IUnknown*>(renderer->resourceView);
			renderer->texture = reinterpret_cast<REX::W32::ID3D11Resource*>(fresh.texture.Get());
			renderer->resourceView = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(fresh.view.Get());
			renderer->width = static_cast<std::uint16_t>(a_side);
			renderer->height = static_cast<std::uint16_t>(a_side);
			D3D11_TEXTURE2D_DESC desc{};
			fresh.texture->GetDesc(&desc);
			renderer->mips = static_cast<std::uint8_t>(desc.MipLevels);
			oldTexture->Release();
			oldView->Release();
			a_retired = std::move(a_gpu);
			a_gpu = std::move(fresh);
			return true;
		}

		bool Resize(Tan& a_tan, std::string& a_error)
		{
			if (!Swap(a_tan.engine.get(), a_tan.gpu, a_tan.retired, SideFor(a_tan))) {
				a_error = "a tan texture could not be created";
				return false;
			}
			spdlog::info("tan: {:08X} '{}' resized to {}", a_tan.actor, a_tan.skin, SideFor(a_tan));  // TODO: temporary
			a_tan.bComposed = false;
			return true;
		}

		// The burn's slopes on a skin, painted from its models when they are not kept; the least lately used goes past kBurnsKept
		Mask* BurnFor(const Receiver& a_receiver, std::uint32_t a_side, std::string& a_error)
		{
			std::string key = "burn|" + a_receiver.key;
			if (const auto it = std::ranges::find(g_burns, key, &Mask::key); it != g_burns.end() && SideOf(it->gpu) == a_side) {
				it->lastUsed = ++g_use;
				return &*it;
			}
			if (!MayBake()) {
				return nullptr;
			}
			const auto started = std::chrono::steady_clock::now();
			std::vector<mesh::Mesh> receiver;
			if (!Receive(a_receiver, receiver, a_error)) {
				return nullptr;
			}
			Mask* burn = nullptr;
			if (const auto it = std::ranges::find(g_burns, key, &Mask::key); it != g_burns.end()) {
				burn = &*it;
			} else if (g_burns.size() >= kBurnsKept) {
				burn = &*std::ranges::min_element(g_burns, {}, &Mask::lastUsed);
			} else {
				burn = &g_burns.emplace_back();
			}
			burn->key.clear();
			if ((SideOf(burn->gpu) != a_side || SideOf(burn->gradient) != a_side) && (!Create(burn->gpu, a_side, DXGI_FORMAT_R16G16B16A16_FLOAT) || !Create(burn->gradient, a_side, DXGI_FORMAT_R16G16B16A16_FLOAT))) {
				a_error = "a burn texture could not be created";
				return nullptr;
			}
			const bool bPainted = bake::BurnSlopes(receiver, burn->gpu.target.Get(), burn->gradient.target.Get(), a_error);
			g_allowanceMs -= MsSince(started);
			if (!bPainted) {
				return nullptr;
			}
			burn->key = std::move(key);
			burn->lastUsed = ++g_use;
			spdlog::info("provider: painted the burn on '{}' in {:.0f} ms", burn->key, MsSince(started));
			return burn;
		}

		// The actor's outfits' masks blended by sun time, when that is not what the texture holds already
		bool Compose(RE::Actor* a_actor, Tan& a_tan, bool a_bForce, std::string& a_error)
		{
			// Nothing is drawn into the tan before the shaders are compiled; asked again later
			if (!bake::Ready()) {
				g_bDeferred = true;
				return false;
			}
			if ((SideOf(a_tan.gpu) != SideFor(a_tan) || FormatOf(a_tan.gpu) != TanFormat()) && !Resize(a_tan, a_error)) {
				return false;
			}
			Receiver receiver;
			if (!ReceiverOf(a_actor, a_tan.bHead, a_tan.skin, a_tan.uv, receiver, a_error)) {
				return false;
			}
			// The pieces' masks past the limit, the least lately used first; none is held between composes
			while (g_masks.size() > g_masksKept) {
				g_masks.erase(std::ranges::min_element(g_masks, {}, &Mask::lastUsed));
			}
			// Each outfit's mask at its own tan, made once from its pieces' masks, the naked body's for none; where several outfits reach the skin they add up to full
			const auto side = SideFor(a_tan);
			std::vector<std::pair<std::string, float>> wanted;
			std::vector<std::pair<std::vector<ID3D11ShaderResourceView*>, float>> masks;
			std::vector<Mask> outfits;
			g_held = g_use;
			for (const auto& outfit : tan::OutfitsOf(a_actor)) {
				if (outfit.amount <= 0.f) {
					continue;
				}
				// An armor no longer in the game is skipped; the outfit's history keeps it
				std::vector<std::vector<RE::FormID>> pieces;
				for (const auto id : outfit.items) {
					if (!RE::TESForm::LookupByID<RE::TESObjectARMO>(id)) {
						spdlog::info("provider: {:08X}'s outfit names the armor {:08X}, no longer in the game; it is skipped", a_actor->GetFormID(), id);
					} else {
						pieces.push_back({ id });
					}
				}
				if (pieces.empty()) {
					pieces.emplace_back();
				}
				std::string key;
				for (const auto& piece : pieces) {
					key += MaskKey(receiver, piece) + ";";
				}
				auto kept = std::ranges::find(a_tan.outfits, key, &Mask::key);
				if (kept != a_tan.outfits.end() && SideOf(kept->gpu) != side) {
					a_tan.outfits.erase(kept);
					kept = a_tan.outfits.end();
				}
				if (kept == a_tan.outfits.end()) {
					std::vector<ID3D11ShaderResourceView*> views;
					for (const auto& piece : pieces) {
						auto* mask = MaskFor(a_actor, receiver, SexOf(a_actor), piece, side, a_error);
						if (!mask) {
							// Not the tan it should be until the bake is done: pending, so each tick asks again
							a_tan.bComposed = false;
							return false;
						}
						views.push_back(mask->gpu.view.Get());
					}
					Mask combined{ key };
					if (!Create(combined.gpu, side, DXGI_FORMAT_BC4_UNORM)) {
						a_error = "an outfit's mask texture could not be created";
						return false;
					}
					if (!bake::Combine(views, combined.gpu.texture.Get(), a_error)) {
						return false;
					}
					spdlog::info("provider: {:08X} '{}'{} keeps an outfit's mask of {} piece(s)", a_actor->GetFormID(), a_tan.skin, a_tan.bHead ? " (head)" : "", pieces.size());
					// Kept on the tan at once, so a later outfit's bake waiting a frame does not make it again
					a_tan.outfits.push_back(combined);
					outfits.push_back(std::move(combined));
				} else {
					outfits.push_back(*kept);
				}
				wanted.emplace_back(std::move(key), outfit.amount);
				masks.push_back({ { outfits.back().gpu.view.Get() }, outfit.amount });
			}
			// The outfits no longer remembered let their masks go
			a_tan.outfits = std::move(outfits);

			// A share that moved less than a hundredth is not worth a blend
			bool bSame = a_tan.bComposed && !a_bForce && wanted.size() == a_tan.composed.size();
			for (std::size_t i = 0; bSame && i < wanted.size(); ++i) {
				bSame = wanted[i].first == a_tan.composed[i].first && std::abs(wanted[i].second - a_tan.composed[i].second) < 0.01f;
			}
			if (bSame) {
				return true;
			}
			auto* skinTexture = a_tan.skinDiffuse ? a_tan.skinDiffuse->rendererTexture : nullptr;
			auto* skinView = skinTexture ? reinterpret_cast<ID3D11ShaderResourceView*>(skinTexture->resourceView) : nullptr;
			const bool bComposedNow = bake::Compose(masks, skinView, a_tan.gpu.texture.Get(), a_error);
			if (!bComposedNow) {
				return false;
			}
			// TODO: temporary, for the tan that goes missing in game
			std::string shares;
			for (const auto& [key, amount] : wanted) {
				shares += std::format(" {:.2f}", amount);
			}
			// TODO: temporary, whether the tan's colour is the skin's diffuse or the grey it falls back to
			std::string under = "none, grey";
			if (skinView) {
				D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
				skinView->GetDesc(&desc);
				under = std::format("'{}' {}x{} format {}", a_tan.skinDiffuse->name.c_str(), skinTexture->width, skinTexture->height, static_cast<int>(desc.Format));
			}
			spdlog::info("tan: {:08X} '{}'{} composed from {} mask(s):{}, engine refs {}, over skin diffuse {}", a_tan.actor, a_tan.skin, a_tan.bHead ? " (head)" : "", masks.size(), shares, a_tan.engine->GetRefCount(), under);
			a_tan.composed = std::move(wanted);
			a_tan.bComposed = true;
			++a_tan.composeCount;
			return true;
		}

		std::uint32_t SideOf(RE::NiSourceTexture* a_texture)
		{
			auto* renderer = a_texture ? a_texture->rendererTexture : nullptr;
			auto* resource = renderer ? reinterpret_cast<ID3D11Resource*>(renderer->texture) : nullptr;
			ComPtr<ID3D11Texture2D> texture;
			D3D11_TEXTURE2D_DESC desc{};
			if (!resource || FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
				return 0;
			}
			texture->GetDesc(&desc);
			return (std::max)(desc.Width, desc.Height);
		}

		// The actor's skin version for a skin texture, square at the longer side of the skin under it, since UVs span the texture whatever its shape; one no skin set holds any more is taken over
		SkinTan* SkinTanFor(RE::Actor* a_actor, const std::string& a_skin, bool a_bHead, bool a_bNormal, RE::NiSourceTexture* a_under, std::uint64_t a_underVersion, std::string& a_error)
		{
			const auto side = SideOf(a_under);
			if (!side) {
				a_error = std::format("the skin under it, '{}', has no texture loaded", a_under->name.c_str());
				return nullptr;
			}
			const auto id = a_actor->GetFormID();
			auto it = std::ranges::find_if(g_skinTans, [&](const SkinTan& a_one) { return a_one.actor == id && a_one.skin == a_skin && a_one.bHead == a_bHead && a_one.bNormal == a_bNormal; });
			if (it == g_skinTans.end()) {
				it = std::ranges::find_if(g_skinTans, [](const SkinTan& a_one) { return a_one.engine && a_one.engine->GetRefCount() == 1; });
			}
			if (it == g_skinTans.end()) {
				it = g_skinTans.insert(g_skinTans.end(), SkinTan{});
			}
			auto& one = *it;
			// A new skin under it, or another actor's slot: made anew, a new engine texture for DCMF to take
			if (one.actor != id || one.skin != a_skin || one.bHead != a_bHead || one.bNormal != a_bNormal || one.under.get() != a_under || SideOf(one.gpu) != side || FormatOf(one.gpu) != TanFormat()) {
				one = SkinTan{ .actor = id, .skin = a_skin, .bHead = a_bHead, .under = RE::NiPointer(a_under), .bNormal = a_bNormal };
				if (!Create(one.gpu, side) || !(one.engine = Wrap(one.gpu.texture.Get(), one.gpu.view.Get(), side))) {
					a_error = "a skin texture could not be created";
					return nullptr;
				}
				spdlog::info("provider: {:08X} '{}'{} gets a skin version of {}x{}, {} in all", id, a_skin, a_bHead ? " (head)" : "", side, side, g_skinTans.size());
			}
			one.underVersion = a_underVersion;
			return &one;
		}

		// The skin version the actor wears already over the same skin, kept on while a bake waits; blended again in place once it is done
		RE::NiSourceTexture* HeldSkinTan(RE::Actor* a_actor, const std::string& a_skin, bool a_bHead, bool a_bNormal, RE::NiSourceTexture* a_under)
		{
			const auto it = std::ranges::find_if(g_skinTans, [&](const SkinTan& a_one) {
				return a_one.actor == a_actor->GetFormID() && a_one.skin == a_skin && a_one.bHead == a_bHead && a_one.bNormal == a_bNormal && a_one.under.get() == a_under && a_one.held;
			});
			return it != g_skinTans.end() ? it->engine.get() : nullptr;
		}

		// The actor's own skin tone, as its base has it
		std::array<float, 3> ToneOf(RE::Actor* a_actor)
		{
			auto* base = a_actor->GetActorBase();
			if (!base) {
				return { 1.f, 1.f, 1.f };
			}
			const auto& color = base->bodyTintColor;
			return { color.red / 255.f, color.green / 255.f, color.blue / 255.f };
		}

		// The tone the tanned skin takes: the tanTint channel, darkened by tanDarkness; the actor's own tone, so no tan shows, while nothing drives the tint
		std::array<float, 3> TintOf(RE::Actor* a_actor, const std::array<float, 3>& a_tone)
		{
			std::array<float, 3> tint{ 1.f, 1.f, 1.f };
			auto* api = DCMF_API::Resources::GetAPI();
			if (!api || api->GetChannelColour(a_actor, kTintKey, tint.data()) != DCMF_API::Resources::APIResult::OK) {
				return a_tone;
			}
			if (float darkness = 0.f; api->GetChannelNumber(a_actor, kDarknessKey, darkness) == DCMF_API::Resources::APIResult::OK) {
				for (auto& channel : tint) {
					channel *= 1.f - std::clamp(darkness, 0.f, 1.f);
				}
			}
			return tint;
		}

		// The skin version made again when its tan or its tint moved
		bool Blend(RE::Actor* a_actor, SkinTan& a_skin, bool a_bForce, std::string& a_error)
		{
			const auto tan = std::ranges::find_if(g_tans, [&](const Tan& a_tan) { return a_tan.actor == a_skin.actor && a_tan.skin == a_skin.skin && a_tan.bHead == a_skin.bHead; });
			if (tan == g_tans.end() || !tan->bComposed) {
				g_bDeferred = true;
				a_error = "its tan is not blended yet";
				return false;
			}
			const auto tone = ToneOf(a_actor);
			const auto tint = TintOf(a_actor, tone);
			if (a_skin.bBlended && !a_bForce && a_skin.composeCount == tan->composeCount && a_skin.blendedVersion == a_skin.underVersion && (a_skin.bNormal || (a_skin.tint == tint && a_skin.tone == tone))) {
				return true;
			}
			auto* renderer = a_skin.under ? a_skin.under->rendererTexture : nullptr;
			auto* under = renderer ? reinterpret_cast<ID3D11ShaderResourceView*>(renderer->resourceView) : nullptr;
			if (!under) {
				a_error = "the skin under it has no texture loaded";
				return false;
			}
			if (a_skin.bNormal) {
				// The burn painted on the same body as the tan
				Receiver receiver;
				if (!ReceiverOf(a_actor, a_skin.bHead, a_skin.skin, tan->uv, receiver, a_error)) {
					return false;
				}
				auto* burn = BurnFor(receiver, SideFor(*tan), a_error);
				if (!burn || !bake::SkinBurn(under, tan->gpu.view.Get(), burn->gpu.view.Get(), burn->gradient.view.Get(), a_skin.bModelSpace, a_skin.gpu.texture.Get(), a_error)) {
					// Pending, so each tick asks again while what was blended last stays on
					a_skin.bBlended = false;
					return false;
				}
			} else if (!bake::SkinTan(under, tan->gpu.view.Get(), tint.data(), tone.data(), a_skin.gpu.texture.Get(), a_error)) {
				return false;
			}
			a_skin.held = tan->engine;
			a_skin.tint = tint;
			a_skin.tone = tone;
			a_skin.composeCount = tan->composeCount;
			a_skin.blendedVersion = a_skin.underVersion;
			a_skin.bBlended = true;
			spdlog::info("provider: {:08X} '{}'{} skin version blended, tint {:.2f} {:.2f} {:.2f}", a_skin.actor, a_skin.skin, a_skin.bHead ? " (head)" : "", tint[0], tint[1], tint[2]);  // TODO: temporary
			return true;
		}

		// What the skin providers share: their actors' updates and their warnings
		class Shared
		{
		public:
			void OnActorUsing(RE::FormID a_actor, bool a_bUsing)
			{
				spdlog::info("provider: {:08X} {} the tan", a_actor, a_bUsing ? "draws" : "no longer draws");
			}

			void Update(RE::Actor* a_actor, float a_seconds)
			{
				LogBiped(a_actor);
				tan::Update(a_actor, a_seconds);
			}

			// TODO: temporary, each skin slot's biped object as the engine filled it: its addon, its resolved skin texture and its live shapes
			static void LogBiped(RE::Actor* a_actor)
			{
				static std::unordered_set<std::string> said;
				const auto& biped = a_actor->GetCurrentBiped();
				if (!biped) {
					return;
				}
				for (const auto [slot, name] : { std::pair{ RE::BIPED_OBJECT::kBody, "body 32" }, std::pair{ RE::BIPED_OBJECT::kHands, "hands 33" }, std::pair{ RE::BIPED_OBJECT::kFeet, "feet 37" },
						 std::pair{ RE::BIPED_OBJECT::kModPelvisSecondary, "slot 52" } }) {
					const auto& object = biped->objects[slot];
					if (!said.insert(std::format("{:08X}|{}|{}", a_actor->GetFormID(), name, static_cast<const void*>(object.partClone.get()))).second) {
						continue;
					}
					auto* item = object.item;
					auto* addon = object.addon;
					auto* skinTexture = object.skinTexture;
					spdlog::info("biped: {:08X} {}: item {:08X} '{}', addon {:08X} model '{}', skinTexture {:08X} diffuse '{}'", a_actor->GetFormID(), name, item ? item->GetFormID() : 0, item ? item->GetName() : "",
						addon ? addon->GetFormID() : 0, addon ? ModelOf(addon, SexOf(a_actor)) : "", skinTexture ? skinTexture->GetFormID() : 0,
						skinTexture ? Normal(skinTexture->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse)) : "");
					if (auto* clone = object.partClone.get()) {
						RE::BSVisit::TraverseScenegraphGeometries(clone, [&](RE::BSGeometry* a_geometry) {
							auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
							auto* material = shader ? static_cast<RE::BSLightingShaderMaterialBase*>(shader->material) : nullptr;
							spdlog::info("biped:     shape '{}': feature {}, skin-tone flag {}, wears '{}'", a_geometry->name.c_str() ? a_geometry->name.c_str() : "",
								material ? static_cast<int>(material->GetFeature()) : -1, shader && shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFaceGenRGBTint) ? "yes" : "no",
								material ? DiffuseOf(material) : "");
							return RE::BSVisit::BSVisitControl::kContinue;
						});
					}
				}
			}

			void Warn(RE::Actor* a_actor, const std::string& a_error)
			{
				// A compose that waits for a later frame's bake is not a failure
				if (g_bDeferred) {
					g_bDeferred = false;
					return;
				}
				if (a_error != _lastError) {
					_lastError = a_error;
					spdlog::warn("provider: {:08X}: {}", a_actor->GetFormID(), a_error);
				}
			}

		private:
			std::string _lastError;
		};

		Shared g_provider;

		// The skin version: asked for a skin set's map, with the skin it replaces under it
		class SkinProvider : public DCMF_API::Resources::ITextureProvider
		{
		public:
			RE::NiSourceTexture* GetTexture(RE::Actor* a_actor, const char* a_part, const char* a_uv, RE::BSGeometry*, RE::NiSourceTexture* a_under, std::uint64_t a_underVersion) noexcept override
			{
				const std::string_view part = a_part ? a_part : "";
				if (!a_actor || (part != "Body" && part != "Hands" && part != "Feet" && part != "Penis" && part != "Head")) {
					return nullptr;
				}
				if (!a_under || !a_under->rendererTexture) {
					g_provider.Warn(a_actor, "the skin version was asked with no skin under it; it goes in a skin set's diffuse");
					return nullptr;
				}
				std::string error;
				std::scoped_lock lock(g_lock);
				// The part's tan
				const bool bHead = part == "Head";
				const auto skin = std::string(part);
				auto* tan = TanFor(a_actor, skin, bHead, part == "Body", error);
				if (tan) {
					tan->uv = a_uv ? a_uv : "";
				}
				if (tan && a_under != tan->skinDiffuse.get()) {
					tan->skinDiffuse = RE::NiPointer(a_under);
					tan->bComposed = false;
				}
				const auto failed = [&]() -> RE::NiSourceTexture* {
					if (auto* held = g_bDeferred ? HeldSkinTan(a_actor, skin, bHead, false, a_under) : nullptr) {
						g_bDeferred = false;
						return held;
					}
					g_provider.Warn(a_actor, error);
					return nullptr;
				};
				if (!tan || !Compose(a_actor, *tan, false, error)) {
					return failed();
				}
				auto* one = SkinTanFor(a_actor, skin, bHead, false, a_under, a_underVersion, error);
				if (!one || !Blend(a_actor, *one, false, error)) {
					return failed();
				}
				return one->engine.get();
			}

			void OnActorUsing(RE::FormID a_actor, bool a_bUsing) noexcept override
			{
				g_provider.OnActorUsing(a_actor, a_bUsing);
			}

			void Update(RE::Actor* a_actor, float a_seconds) noexcept override
			{
				g_provider.Update(a_actor, a_seconds);
			}
		};

		SkinProvider g_skinProvider;

		// How the face's skin shapes read their normal map, from the face's file
		bool FaceModelSpace(RE::Actor* a_actor, bool& a_out, std::string& a_error)
		{
			RE::NiPointer<RE::NiNode> root;
			const auto model = FaceModel(a_actor);
			if (model.empty() || RE::BSModelDB::Demand(model.c_str(), root, RE::BSModelDB::DBTraits::ArgsType{}) != RE::BSResource::ErrorCode::kNone || !root) {
				a_error = std::format("the face model '{}' would not load", model);
				return false;
			}
			bool bFound = false;
			RE::BSVisit::TraverseScenegraphGeometries(root.get(), [&](RE::BSGeometry* a_geometry) {
				auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
				auto* material = shader ? static_cast<RE::BSLightingShaderMaterialBase*>(shader->material) : nullptr;
				if (!material || !IsSkin(material)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				a_out = shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);
				bFound = true;
				return RE::BSVisit::BSVisitControl::kStop;
			});
			if (!bFound) {
				a_error = std::format("the face model '{}' has no skin shape", model);
			}
			return bFound;
		}

		// The skin normal version: asked for a skin set's normal map, with the skin's own under it
		class SkinNormalProvider : public DCMF_API::Resources::ITextureProvider
		{
		public:
			RE::NiSourceTexture* GetTexture(RE::Actor* a_actor, const char* a_part, const char* a_uv, RE::BSGeometry*, RE::NiSourceTexture* a_under, std::uint64_t a_underVersion) noexcept override
			{
				const std::string_view part = a_part ? a_part : "";
				if (!a_actor || (part != "Body" && part != "Hands" && part != "Feet" && part != "Penis" && part != "Head")) {
					return nullptr;
				}
				if (!a_under || !a_under->rendererTexture) {
					g_provider.Warn(a_actor, "the skin normal version was asked with no normal map under it; it goes in a skin set's normal");
					return nullptr;
				}
				std::string error;
				std::scoped_lock lock(g_lock);
				// The part's skin shapes say how its normal map is read; its tan is the diffuse version's
				const bool bHead = part == "Head";
				bool bModelSpace = false;
				const auto skin = std::string(part);
				if (bHead) {
					if (!FaceModelSpace(a_actor, bModelSpace, error)) {
						g_provider.Warn(a_actor, error);
						return nullptr;
					}
				} else {
					Skin of;
					if (!SkinOf(a_actor, part, of, error)) {
						g_provider.Warn(a_actor, error);
						return nullptr;
					}
					bModelSpace = of.bModelSpace;
				}
				auto* tan = TanFor(a_actor, skin, bHead, part == "Body", error);
				if (tan) {
					tan->uv = a_uv ? a_uv : "";
				}
				const auto failed = [&]() -> RE::NiSourceTexture* {
					if (auto* held = g_bDeferred ? HeldSkinTan(a_actor, skin, bHead, true, a_under) : nullptr) {
						g_bDeferred = false;
						return held;
					}
					g_provider.Warn(a_actor, error);
					return nullptr;
				};
				if (!tan || !Compose(a_actor, *tan, false, error)) {
					return failed();
				}
				auto* one = SkinTanFor(a_actor, skin, bHead, true, a_under, a_underVersion, error);
				if (one) {
					one->bModelSpace = bModelSpace;
				}
				if (!one || !Blend(a_actor, *one, false, error)) {
					return failed();
				}
				return one->engine.get();
			}

			void OnActorUsing(RE::FormID a_actor, bool a_bUsing) noexcept override
			{
				g_provider.OnActorUsing(a_actor, a_bUsing);
			}

			void Update(RE::Actor* a_actor, float a_seconds) noexcept override
			{
				g_provider.Update(a_actor, a_seconds);
			}
		};

		SkinNormalProvider g_skinNormalProvider;

		// The tint moved: the actor's skin versions blended again
		class TintListener : public DCMF_API::Resources::IChannelListener
		{
		public:
			void OnChannelChanged(RE::FormID a_actor, const char* a_key) noexcept override
			{
				if (a_key && (std::string_view(a_key) == kTintKey || std::string_view(a_key) == kDarknessKey)) {
					if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_actor)) {
						Changed(actor);
					}
				}
			}
		};

		TintListener g_tintListener;
	}

	DCMF_API::Resources::ITextureProvider* GetSkin()
	{
		return &g_skinProvider;
	}

	DCMF_API::Resources::ITextureProvider* GetSkinNormal()
	{
		return &g_skinNormalProvider;
	}

	DCMF_API::Resources::IChannelListener* GetTintListener()
	{
		return &g_tintListener;
	}

	std::vector<RE::FormID> Worn(RE::Actor* a_actor)
	{
		std::vector<RE::FormID> worn;
		std::scoped_lock lock(g_blacklistLock);
		if (const auto& biped = a_actor->GetCurrentBiped()) {
			for (const auto& object : biped->objects) {
				if (object.item && object.item->Is(RE::FormType::Armor) && object.addon && object.partClone && !std::ranges::binary_search(g_blacklist, object.item->GetFormID())) {
					worn.push_back(object.item->GetFormID());
				}
			}
		}
		std::ranges::sort(worn);
		worn.erase(std::unique(worn.begin(), worn.end()), worn.end());
		return worn;
	}

	void LoadBlacklist()
	{
		auto* data = RE::TESDataHandler::GetSingleton();
		std::scoped_lock lock(g_blacklistLock);
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(kBlacklistFolder, error)) {
			const auto name = entry.path().filename().string();
			if (!name.ends_with(".blacklist.json")) {
				continue;
			}
			std::ifstream file(entry.path());
			const auto json = nlohmann::json::parse(file, nullptr, false);
			if (json.is_discarded() || !json.is_object() || !json.contains("armors") || !json["armors"].is_array()) {
				spdlog::error("blacklist: {} is not a JSON object with an \"armors\" list; it is skipped", name);
				continue;
			}
			for (const auto& armor : json["armors"]) {
				const auto text = [&](const char* a_key) { return armor.is_object() && armor.contains(a_key) && armor[a_key].is_string() ? armor[a_key].get<std::string>() : std::string{}; };
				const auto plugin = text("pluginName");
				const auto id = text("formID");
				RE::FormID local = 0;
				try {
					local = static_cast<RE::FormID>(std::stoul(id, nullptr, 16));
				} catch (const std::exception&) {
				}
				if (plugin.empty() || !local) {
					spdlog::error("blacklist: {}: an entry without a pluginName and a hex formID; it is skipped", name);
					continue;
				}
				if (!data || !data->LookupModByName(plugin)) {
					spdlog::info("blacklist: {}: '{}' is not loaded; its armor {} is skipped", name, plugin, id);
					continue;
				}
				auto* form = data->LookupForm<RE::TESObjectARMO>(local, plugin);
				if (!form) {
					spdlog::error("blacklist: {}: '{}' has no armor {}; the entry is skipped", name, plugin, id);
					continue;
				}
				g_blacklist.push_back(form->GetFormID());
			}
		}
		std::ranges::sort(g_blacklist);
		g_blacklist.erase(std::unique(g_blacklist.begin(), g_blacklist.end()), g_blacklist.end());
		spdlog::info("blacklist: {} armors count as not worn", g_blacklist.size());
	}

	std::vector<std::pair<RE::TESObjectARMO*, bool>> WornArmors(RE::Actor* a_actor)
	{
		std::vector<std::pair<RE::TESObjectARMO*, bool>> out;
		std::scoped_lock lock(g_blacklistLock);
		if (const auto& biped = a_actor ? a_actor->GetCurrentBiped() : nullptr) {
			for (const auto& object : biped->objects) {
				auto* armor = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
				if (armor && object.addon && object.partClone && !std::ranges::contains(out, armor, &std::pair<RE::TESObjectARMO*, bool>::first)) {
					out.emplace_back(armor, std::ranges::binary_search(g_blacklist, armor->GetFormID()));
				}
			}
		}
		return out;
	}

	void Blacklist(RE::FormID a_armor)
	{
		auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_armor);
		auto* file = armor ? armor->GetFile(0) : nullptr;
		if (!file) {
			spdlog::error("blacklist: no armor {:08X} to blacklist", a_armor);
			return;
		}
		std::scoped_lock lock(g_blacklistLock);
		if (std::ranges::binary_search(g_blacklist, a_armor)) {
			return;
		}
		g_blacklist.insert(std::ranges::upper_bound(g_blacklist, a_armor), a_armor);
		const auto path = std::filesystem::path(kBlacklistFolder) / "custom.blacklist.json";
		nlohmann::json json = nlohmann::json::object();
		if (std::ifstream in(path); in) {
			json = nlohmann::json::parse(in, nullptr, false);
			if (json.is_discarded() || !json.is_object()) {
				spdlog::error("blacklist: {} is not a JSON object; {:08X} is blacklisted until the game closes, the file left as it is", path.string(), a_armor);
				return;
			}
		}
		if (!json.contains("armors") || !json["armors"].is_array()) {
			json["armors"] = nlohmann::json::array();
		}
		json["armors"].push_back({ { "pluginName", std::string(file->GetFilename()) }, { "formID", std::format("0x{:X}", armor->GetLocalFormID()) } });
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		std::ofstream out(path);
		out << json.dump(4) << "\n";
		if (!out) {
			spdlog::error("blacklist: {} could not be written; {:08X} is blacklisted until the game closes", path.string(), a_armor);
			return;
		}
		spdlog::info("blacklist: '{}' ({:08X}) added to {}", armor->GetName(), a_armor, path.string());
	}

	bool Pending(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		return std::ranges::any_of(g_tans, [&](const Tan& a_tan) { return a_tan.actor == a_actor->GetFormID() && !a_tan.bComposed; }) ||
		       std::ranges::any_of(g_skinTans, [&](const SkinTan& a_skin) { return a_skin.actor == a_actor->GetFormID() && !a_skin.bBlended; });
	}

	void Changed(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		for (auto& tan : g_tans) {
			std::string error;
			if (tan.actor == a_actor->GetFormID() && !Compose(a_actor, tan, false, error)) {
				g_provider.Warn(a_actor, error);
			}
		}
		for (auto& skin : g_skinTans) {
			std::string error;
			if (skin.actor == a_actor->GetFormID() && skin.engine && skin.engine->GetRefCount() > 1 && !Blend(a_actor, skin, false, error)) {
				g_provider.Warn(a_actor, error);
			}
		}
	}

	std::vector<std::pair<std::string, ID3D11ShaderResourceView*>> Preview(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		std::vector<std::pair<std::string, ID3D11ShaderResourceView*>> out;
		for (const auto& tan : g_tans) {
			// Only what a skin version reads; a tan left from an earlier skin is held by us alone
			if (tan.actor == a_actor->GetFormID() && tan.bComposed && tan.engine->GetRefCount() > 1) {
				out.emplace_back(tan.skin, tan.gpu.view.Get());
			}
		}
		return out;
	}

	std::string Dump(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
		auto* context = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
		auto directory = SKSE::log::log_directory();
		if (!context || !directory) {
			return "no tan texture to save";
		}
		// One file per skin texture, named after it
		std::string saved;
		for (const auto& tan : g_tans) {
			if (tan.actor != a_actor->GetFormID() || !tan.bComposed) {
				continue;
			}
			const auto path = *directory / std::format("DynamicSunExposure {:08X} {}.dds", a_actor->GetFormID(), std::filesystem::path(tan.skin).stem().string());
			if (const auto result = DirectX::SaveDDSTextureToFile(context, tan.gpu.texture.Get(), path.c_str()); FAILED(result)) {
				return std::format("could not save {} (0x{:08X})", path.string(), static_cast<std::uint32_t>(result));
			}
			spdlog::info("provider: the tan saved to {}", path.string());
			saved += (saved.empty() ? "" : ", ") + path.string();
		}
		// The skin versions too, named after the skin and what they hold
		for (const auto& skin : g_skinTans) {
			if (skin.actor != a_actor->GetFormID() || !skin.bBlended) {
				continue;
			}
			const auto path = *directory / std::format("DynamicSunExposure {:08X} {} skin {}.dds", a_actor->GetFormID(), std::filesystem::path(skin.skin).stem().string(), skin.bNormal ? "normal" : "diffuse");
			if (const auto result = DirectX::SaveDDSTextureToFile(context, skin.gpu.texture.Get(), path.c_str()); FAILED(result)) {
				return std::format("could not save {} (0x{:08X})", path.string(), static_cast<std::uint32_t>(result));
			}
			spdlog::info("provider: a skin version saved to {}", path.string());
			saved += (saved.empty() ? "" : ", ") + path.string();
		}
		return saved.empty() ? "no tan texture to save" : saved;
	}

	void Rebake(RE::Actor* a_actor)
	{
		std::scoped_lock lock(g_lock);
		for (auto& mask : g_masks) {
			mask.key.clear();
			mask.lastUsed = 0;
		}
		for (auto& burn : g_burns) {
			burn.key.clear();
			burn.lastUsed = 0;
		}
		// Every tan of the actor drawn again, now or, one bake a frame, as later updates come; the masks' keys alone would call them unchanged
		for (auto& tan : g_tans) {
			tan.outfits.clear();
			if (tan.actor == a_actor->GetFormID()) {
				tan.bComposed = false;
			}
		}
		for (auto& tan : g_tans) {
			std::string error;
			if (tan.actor == a_actor->GetFormID() && !Compose(a_actor, tan, true, error)) {
				g_provider.Warn(a_actor, error);
			}
		}
		for (auto& skin : g_skinTans) {
			std::string error;
			if (skin.actor == a_actor->GetFormID() && skin.engine && skin.engine->GetRefCount() > 1 && !Blend(a_actor, skin, true, error)) {
				g_provider.Warn(a_actor, error);
			}
		}
	}

	float& BakeBudget() { return g_budgetMs; }

	std::size_t& MasksKept() { return g_masksKept; }
}
