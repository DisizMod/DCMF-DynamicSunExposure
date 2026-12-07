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

#include "Mesh.h"

namespace dse::bake
{
	// The sun exposure of the receiver's skin, packed into a_mask (square, BC4): rays out of the skin along its normal that
	// the casters stop cover it; the error says why not
	bool Exposure(const std::vector<mesh::Mesh>& a_receiver, const std::vector<mesh::Mesh>& a_casters, ID3D11Texture2D* a_mask, std::string& a_error);

	// The tan line's blur over the body, its sigma in game units; 0 for none. Read at the next bake
	float& Softness();

	// How far from the skin armor still covers it, in game units. Read at the next bake
	float& Reach();

	// Rays per texel, 1, 5 or 9: along the normal, the rest in a cone round it. Read at the next bake
	std::uint32_t& Rays();

	// 0: the rays alone decide the tan. 1: times how much the skin faces 21 suns over the sky, summed by weight.
	// 2: times how much it faces the sun it faces best. Read at the next bake
	std::uint32_t& SunMode();

	// How the rays' answers are softened, over Softness()'s width: 0 not, 1 a blur over the body, 2 that blur where it is
	// darker only, 3 a fade by the distance to covered skin over the body, 4 the same over the texture, 5 a blur as wide as
	// the armor is far from the skin times the cone's spread, at most the width, over the texture, 6 a blur over the texture's neighbouring
	// texels weighted by their distance over the body. Read at the next bake
	std::uint32_t& Softening();

	// The cone's rays spread over its disc and turned at random per texel, rather than one along the normal and the rest
	// on its rim. Read at the next bake
	bool& Jitter();

	// The cone's half angle, in degrees. Read at the next bake
	float& Spread();

	// The feathers' fade over their width: 0 linear, 1 an S, 2 fast at the line, 3 slow at it. Read at the next bake
	std::uint32_t& FadeCurve();

	// The texture's feather no wider than the armor's distance from the skin times the cone's spread. Read at the next bake
	bool& FeatherByCloth();

	// The texture's feather no wider than the covered line is thick. Read at the next bake
	bool& FeatherByLine();

	// The blur by the armor's distance no narrower than this, in game units; Softness() is its widest. Read at the next bake
	float& MinWidth();

	// Noise over the body moving the line where the tan is part way, so a soft edge is not airbrushed: its strength, 0 to
	// 1, and its features' size in game units. Read at the next bake
	float& NoiseStrength();
	float& NoiseSize();

	// Armor shades less the further it is from the skin: fully where it touches, not at all at Reach(). Read at the next bake
	bool& FadeByReach();

	// The alpha from which see-through armor shades: none at it, fully when opaque, for every mesh whatever its own threshold. Read at the next bake
	float& MinAlpha();

	// Noise over the body shifting where the rays start along the skin, so even a sharp line does not follow the armor
	// exactly: how far, in game units, and its features' size in game units. Read at the next bake
	float& Wobble();
	float& WobbleSize();

	// Uneven tan: how much warped noise over the body thins it in places, 0 to 1, and its features in game units. Read at the next bake
	float& PatchStrength();
	float& PatchSize();

	// Whether the bake's shaders are compiled; the first call compiles them, or loads them from the cache, before it returns
	bool Ready();

	// The masks' side in texels, 1024, 2048 or 4096. Read at the next bake
	std::uint32_t& Size();

	// The side of the hands' and other skin textures' masks but the head's, as Size
	std::uint32_t& SmallSize();

	// The side of the head's masks, as Size
	std::uint32_t& HeadSize();

	// The burn's slopes along the receiver's u and v, painted from its 3D body so its seams agree, into a_target (RGBA16F): slope
	// along u, along v, how far into a crack, 1 where the body is; and into a_gradient (RGBA16F) the burn height's gradient in model space
	bool BurnSlopes(const std::vector<mesh::Mesh>& a_receiver, ID3D11RenderTargetView* a_target, ID3D11RenderTargetView* a_gradient, std::string& a_error);

	// The burn's cracks: their cells' size, width and depth in game units; its blisters' cells in game units and the share
	// that blister; how strongly it bends the light. Read at the next bake, the strength at the next blend
	float& CrackSize();
	float& CrackWidth();
	float& CrackDepth();
	float& BlisterSize();
	float& BlisterDensity();
	float& BurnStrength();

	// An actor's tan: each outfit's exposure, the least its pieces' masks made by Exposure give (1 to 32 of them), weighted by
	// its tan (0 to 1, added up to full), into a_target's alpha, over the skin's own diffuse in its colour (grey with none), so
	// the overlay tinted is the skin tinted, packed into a_tan (BC3)
	bool Compose(const std::vector<std::pair<std::vector<ID3D11ShaderResourceView*>, float>>& a_outfits, ID3D11ShaderResourceView* a_skin, ID3D11Texture2D* a_tan, std::string& a_error);

	// One outfit's pieces' masks made by Exposure (1 to 32 of them, a_mask's side) as one, the least they give, packed into a_mask (BC4)
	bool Combine(const std::vector<ID3D11ShaderResourceView*>& a_masks, ID3D11Texture2D* a_mask, std::string& a_error);

	// A skin with the tan in it: by the tan's alpha (a_tan, any side), the texel that under the engine's tint at a_tone (the
	// actor's own) comes out as the skin would at a_tint; its own alpha kept, packed into a_out (square, any side, BC3)
	bool SkinTan(ID3D11ShaderResourceView* a_under, ID3D11ShaderResourceView* a_tan, const float* a_tint, const float* a_tone, ID3D11Texture2D* a_out, std::string& a_error);

	// A skin's normal map with the burn in it: where tanned (a_tan), a_under's normal tilted by the burn, along the gradient
	// BurnSlopes painted (a_gradient) for a model-space map or by its slopes for a tangent-space one; packed into a_out (square, BC3)
	bool SkinBurn(ID3D11ShaderResourceView* a_under, ID3D11ShaderResourceView* a_tan, ID3D11ShaderResourceView* a_slopes, ID3D11ShaderResourceView* a_gradient, bool a_bModelSpace, ID3D11Texture2D* a_out, std::string& a_error);
}
