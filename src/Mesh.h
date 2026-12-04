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

#include <functional>

namespace dse::mesh
{
	struct Vertex
	{
		float px, py, pz;
		float u, v;
		float nx, ny, nz;
	};

	// A shape's triangles in its model's space, with what its diffuse lets through
	struct Mesh
	{
		std::vector<Vertex> vertices;
		std::vector<std::uint32_t> indices;
		RE::NiPointer<RE::NiSourceTexture> diffuse;  // set when the shape tests or blends alpha
		float cutoff = 0.5f;                         // alpha below which light goes through
	};

	// Every lit triangle shape under a_root that a_keep takes, read from the CPU copies the engine keeps
	// a_swap, when given, names a texture set to use in place of a shape's own (an armor's texture swaps); a_positions, when given,
	// writes a shape's positions (x, y, z per vertex, in its skin space) in place of the copy's, as an actor's morphs put it
	void Gather(RE::NiAVObject* a_root, const std::function<bool(RE::BSGeometry*, RE::BSLightingShaderMaterialBase*)>& a_keep, std::vector<Mesh>& a_out,
		const std::function<RE::BSTextureSet*(RE::BSGeometry*)>& a_swap = {}, const std::function<bool(RE::BSGeometry*, std::vector<float>&)>& a_positions = {});
}
