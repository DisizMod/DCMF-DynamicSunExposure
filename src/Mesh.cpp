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

#include "Mesh.h"

#include <DirectXPackedVector.h>

namespace dse::mesh
{
	namespace
	{
		using A = RE::BSGraphics::Vertex::Attribute;

		float Half(const std::uint8_t* a_at)
		{
			return DirectX::PackedVector::XMConvertHalfToFloat(*reinterpret_cast<const std::uint16_t*>(a_at));
		}

		// Positions are four halves when the next attribute starts at byte 8, three floats and a bitangent otherwise
		bool PositionsAreHalves(RE::BSGraphics::VertexDesc a_desc)
		{
			std::uint32_t next = a_desc.GetSize();
			for (const auto attribute : { A::VA_TEXCOORD0, A::VA_TEXCOORD1, A::VA_NORMAL, A::VA_BINORMAL, A::VA_COLOR, A::VA_SKINNING, A::VA_EYEDATA }) {
				if (const auto offset = a_desc.GetAttributeOffset(attribute); offset != 0 && offset < next) {
					next = offset;
				}
			}
			return next < 12;
		}

		// Bodies lit by a model-space normal map ship no vertex normals
		void ComputeNormals(Mesh& a_mesh)
		{
			for (auto& v : a_mesh.vertices) {
				v.nx = v.ny = v.nz = 0.f;
			}
			for (std::size_t i = 0; i + 2 < a_mesh.indices.size(); i += 3) {
				auto& a = a_mesh.vertices[a_mesh.indices[i]];
				auto& b = a_mesh.vertices[a_mesh.indices[i + 1]];
				auto& c = a_mesh.vertices[a_mesh.indices[i + 2]];
				const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
				const float vx = c.px - a.px, vy = c.py - a.py, vz = c.pz - a.pz;
				const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
				for (auto* v : { &a, &b, &c }) {
					v->nx += nx;
					v->ny += ny;
					v->nz += nz;
				}
			}
			for (auto& v : a_mesh.vertices) {
				const float length = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
				if (length > 1e-6f) {
					v.nx /= length;
					v.ny /= length;
					v.nz /= length;
				} else {
					v.nz = 1.f;
				}
			}
		}

		// One buffer's vertices and a list of its triangles' indices into a_out, after what a_out holds
		bool Read(RE::BSGraphics::VertexDesc a_desc, const std::uint8_t* a_raw, std::uint32_t a_vertexCount, const std::uint16_t* a_indices, std::uint32_t a_indexCount, Mesh& a_out, bool& a_bHasNormals)
		{
			if (!a_raw || !a_indices || a_vertexCount == 0 || a_indexCount == 0) {
				return false;
			}
			const auto stride = a_desc.GetSize();
			const bool bHalves = PositionsAreHalves(a_desc);
			const auto uvOffset = a_desc.GetAttributeOffset(A::VA_TEXCOORD0);
			const auto normalOffset = a_desc.GetAttributeOffset(A::VA_NORMAL);
			// A face part's buffer has no positions, so its UVs can start at byte 0
			using F = RE::BSGraphics::Vertex::Flags;
			if ((!a_desc.HasFlag(F::VF_UV) && uvOffset == 0) || uvOffset + 4 > stride) {
				return false;
			}
			a_bHasNormals = (a_desc.HasFlag(F::VF_NORMAL) || normalOffset != 0) && normalOffset + 4 <= stride;

			const auto first = static_cast<std::uint32_t>(a_out.vertices.size());
			a_out.vertices.reserve(first + a_vertexCount);
			for (std::uint32_t i = 0; i < a_vertexCount; ++i) {
				const auto* v = a_raw + static_cast<std::size_t>(i) * stride;
				Vertex out{};
				if (bHalves) {
					out.px = Half(v);
					out.py = Half(v + 2);
					out.pz = Half(v + 4);
				} else {
					const auto* f = reinterpret_cast<const float*>(v);
					out.px = f[0];
					out.py = f[1];
					out.pz = f[2];
				}
				out.u = Half(v + uvOffset);
				out.v = Half(v + uvOffset + 2);
				if (a_bHasNormals) {
					const auto* b = v + normalOffset;
					out.nx = b[0] / 255.f * 2.f - 1.f;
					out.ny = b[1] / 255.f * 2.f - 1.f;
					out.nz = b[2] / 255.f * 2.f - 1.f;
				}
				a_out.vertices.push_back(out);
			}
			// Third-party bytes: every index kept inside the buffer
			for (std::uint32_t i = 0; i < a_indexCount; ++i) {
				a_out.indices.push_back(first + (std::min)(static_cast<std::uint32_t>(a_indices[i]), a_vertexCount - 1));
			}
			return true;
		}
	}

	void Gather(RE::NiAVObject* a_root, const std::function<bool(RE::BSGeometry*, RE::BSLightingShaderMaterialBase*)>& a_keep, std::vector<Mesh>& a_out,
		const std::function<RE::BSTextureSet*(RE::BSGeometry*)>& a_swap, const std::function<bool(RE::BSGeometry*, std::vector<float>&)>& a_positions)
	{
		if (!a_root) {
			return;
		}
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			auto& runtime = a_geometry->GetGeometryRuntimeData();
			auto* triShape = a_geometry->AsTriShape();
			auto* shader = runtime.shaderProperty ? netimmerse_cast<RE::BSLightingShaderProperty*>(runtime.shaderProperty.get()) : nullptr;
			auto* material = shader ? static_cast<RE::BSLightingShaderMaterialBase*>(shader->material) : nullptr;
			if (!triShape || !material || a_geometry->GetAppCulled() || !a_keep(a_geometry, material)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}

			Mesh mesh;
			bool bHasNormals = true;
			if (runtime.skinInstance && runtime.skinInstance->skinPartition && runtime.skinInstance->skinPartition->numPartitions > 0) {
				// Every partition's buffer holds the whole mesh's vertices and its own triangles; the vertices are read once
				auto* skin = runtime.skinInstance->skinPartition.get();
				std::vector<std::uint16_t> mapped;
				for (std::uint32_t p = 0; p < skin->numPartitions; ++p) {
					auto& partition = skin->partitions[p];
					auto* buffer = partition.buffData;
					if (!buffer || !buffer->rawVertexData) {
						continue;
					}
					const std::uint16_t* indices = buffer->rawIndexData;
					const std::uint32_t indexCount = partition.triangles * 3u;
					if (!indices && partition.triList) {
						mapped.clear();
						for (std::uint32_t i = 0; i < indexCount; ++i) {
							const auto local = partition.triList[i];
							mapped.push_back(partition.vertexMap && local < partition.vertices ? partition.vertexMap[local] : local);
						}
						indices = mapped.data();
					}
					if (mesh.vertices.empty()) {
						Read(buffer->vertexDesc, buffer->rawVertexData, skin->vertexCount, indices, indexCount, mesh, bHasNormals);
					} else {
						Mesh more;
						bool bMoreNormals = true;
						if (Read(buffer->vertexDesc, buffer->rawVertexData, skin->vertexCount, indices, indexCount, more, bMoreNormals)) {
							mesh.indices.insert(mesh.indices.end(), more.indices.begin(), more.indices.end());
						}
					}
				}
			} else if (auto* data = runtime.rendererData) {
				Read(data->vertexDesc, data->rawVertexData, triShape->GetTrishapeRuntimeData().vertexCount, data->rawIndexData, triShape->GetTrishapeRuntimeData().triangleCount * 3u, mesh, bHasNormals);
			}
			if (mesh.indices.empty()) {
				spdlog::warn("mesh: '{}' has no CPU copy of its triangles; it is left out", a_geometry->name.c_str() ? a_geometry->name.c_str() : "");
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			// A face part is a dynamic shape: its positions are the engine's own block, not the static buffer's
			if (auto* dynamic = a_geometry->AsDynamicTriShape()) {
				auto& block = dynamic->GetDynamicTrishapeRuntimeData();
				const auto count = static_cast<std::uint32_t>(mesh.vertices.size());
				const auto stride = count ? block.dataSize / count : 0u;
				if (!block.dynamicData || stride < sizeof(float) * 3) {
					spdlog::warn("mesh: '{}' is a dynamic shape with no positions; it is left out", a_geometry->name.c_str() ? a_geometry->name.c_str() : "");
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const auto* bytes = static_cast<const std::uint8_t*>(block.dynamicData);
				for (std::uint32_t v = 0; v < count; ++v) {
					const auto* position = reinterpret_cast<const float*>(bytes + static_cast<std::size_t>(v) * stride);
					mesh.vertices[v].px = position[0];
					mesh.vertices[v].py = position[1];
					mesh.vertices[v].pz = position[2];
				}
			}
			// Moved as the actor's morphs move it, its normals made again from where its triangles now lie
			if (a_positions) {
				std::vector<float> xyz(mesh.vertices.size() * 3);
				if (a_positions(a_geometry, xyz)) {
					for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
						mesh.vertices[v].px = xyz[v * 3];
						mesh.vertices[v].py = xyz[v * 3 + 1];
						mesh.vertices[v].pz = xyz[v * 3 + 2];
					}
					bHasNormals = false;
				}
			}
			if (!bHasNormals) {
				ComputeNormals(mesh);
			}
			// Where the shape reads its texture: its UVs through the shader's scale and offset, as the engine draws it
			const auto& scale = material->texCoordScale[0];
			const auto& offset = material->texCoordOffset[0];
			if (scale.x != 1.f || scale.y != 1.f || offset.x != 0.f || offset.y != 0.f) {
				for (auto& vertex : mesh.vertices) {
					vertex.u = vertex.u * scale.x + offset.x;
					vertex.v = vertex.v * scale.y + offset.y;
				}
			}
			// Skinned vertices are in the shape's skin space; out of it every worn mesh shares the skeleton's bind space
			if (runtime.skinInstance && runtime.skinInstance->skinData) {
				const auto toBind = runtime.skinInstance->skinData->rootParentToSkin.Invert();
				for (auto& v : mesh.vertices) {
					const auto p = toBind * RE::NiPoint3{ v.px, v.py, v.pz };
					const auto n = toBind.rotate * RE::NiPoint3{ v.nx, v.ny, v.nz };
					v.px = p.x, v.py = p.y, v.pz = p.z;
					v.nx = n.x, v.ny = n.y, v.nz = n.z;
				}
			}
			if (const auto& alpha = runtime.alphaProperty; alpha && (alpha->GetAlphaTesting() || alpha->GetAlphaBlending())) {
				// A model read from its file has its textures' paths but not always the textures; they are loaded here
				auto* swapped = a_swap ? a_swap(a_geometry) : nullptr;
				mesh.diffuse = swapped ? nullptr : material->diffuseTexture;
				if (auto* set = swapped ? swapped : material->textureSet.get(); (!mesh.diffuse || !mesh.diffuse->rendererTexture) && set) {
					set->SetTexture(RE::BSTextureSet::Texture::kDiffuse, mesh.diffuse);
				}
				if (!mesh.diffuse || !mesh.diffuse->rendererTexture) {
					spdlog::warn("mesh: '{}' is see-through but its diffuse would not load; it casts solid", a_geometry->name.c_str() ? a_geometry->name.c_str() : "");
				}
				mesh.cutoff = alpha->GetAlphaTesting() ? alpha->alphaThreshold / 255.f : 0.5f;
			}
			a_out.push_back(std::move(mesh));
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}
}
