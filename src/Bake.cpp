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

#include "Bake.h"

#include <DirectXMath.h>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <wrl/client.h>

namespace dse::bake
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using namespace DirectX;

		float g_reach = 10.f;                    // how far from the skin armor still covers it, in game units
		bool g_bFadeByReach = true;            // armor shades less the further it is from the skin, none at the reach
		std::uint32_t g_rays = 9;                // rays per texel: along the normal, the rest in a cone round it
		std::uint32_t g_sunMode = 0;             // as SunMode() says
		std::uint32_t g_softening = 1;           // as Softening() says
		bool g_bJitter = false;                  // the cone's rays spread over its disc and turned at random per texel
		float g_spread = 24.2f;                  // the cone's half angle, in degrees
		std::uint32_t g_fadeCurve = 1;           // as FadeCurve() says
		bool g_bFeatherByCloth = false;          // the feather no wider than the armor's distance times the cone's spread
		bool g_bFeatherByLine = false;           // the feather no wider than the covered line is thick
		float g_minWidth = 0.f;                  // the blur by the armor's distance no narrower than this, in game units
		float g_noiseStrength = 0.f;             // how far noise moves the line where the tan is part way, 0 to 1
		float g_noiseSize = 4.f;                 // the noise's features, in game units
		float g_crackSize = 1.5f;                // the burn's crack cells, in game units
		float g_crackWidth = 0.05f;              // how wide a crack is, in game units
		float g_crackDepth = 0.05f;              // how deep a crack is, in game units
		float g_blisterSize = 0.3f;              // the cells a blister may sit in, in game units
		float g_blisterDensity = 0.2f;           // the share of those cells that blister
		float g_burnStrength = 1.f;              // how strongly the burn bends the light, times the tan
		float g_minAlpha = 0.1f;                // see-through armor shades from none at this alpha to full when opaque, whatever the mesh's own threshold
		float g_wobble = 0.f;                   // how far noise shifts where the rays start along the skin, in game units
		float g_wobbleSize = 4.f;                // the wobble's features, in game units
		float g_patchStrength = 0.f;             // how much the patches thin the tan, 0 to 1
		float g_patchSize = 8.f;                 // the patches' features, in game units
		constexpr float kUnderSkin = 0.5f;       // rays start this far under the skin, so armor clipping into it still covers
		constexpr std::uint32_t kTextures = 32;  // see-through armor textures one bake can test; past these a shape covers solid
		float g_softness = 0.f;  // the tan line's blur over the body, its sigma in game units; 0 leaves the rays' answers as they are
		constexpr float kClothSearch = 2.f;     // how far round a texel the armor's distance is looked for, in game units
		constexpr float kVoxel = 0.5f;            // the blur grid's voxel, in game units, grown past kVoxels
		constexpr std::uint64_t kVoxels = 4'000'000;
		std::uint32_t g_size = 2048;     // the masks' side, in texels
		std::uint32_t g_smallSize = 1024;  // the side of the masks of the hands and every other skin but the body's and the head's
		std::uint32_t g_headSize = 1024;   // the head's masks' side

		constexpr const char* kShadersHead = R"(
cbuffer Constants : register(b0)
{
	float4 params;   // reach (exposure) or weight (compose), start under the skin, the mask's strength
	float4 gridLo;   // the blur grid's low corner, and its voxels per game unit
	int4 gridSize;   // voxels along x, y and z; the axis a blur pass runs along
	float4 blur;     // the blur's sigma and reach, in voxels
	int4 sunMode;    // 0 the rays alone, 1 times the suns' weighted sum of facing, 2 times the best facing of a sun; 1 to fade the shade by the reach
	float4 soft;     // the softening as Softening() says, its width in game units, the cone's spread as a tangent, 1 for a jittered cone
	int4 jump;       // a jump flood pass's step, and the texture's side
	float4 feather;  // the feathers' curve as FadeCurve() says, 1 to cap the width by the armor's distance, 1 to cap it by the line's thickness; the blur by the armor's distance's least width
	float4 noise;    // the edge noise's strength and its features per game unit; the line wobble's reach in game units and its features per game unit
	float4 burn;     // the burn's crack cells, crack width, crack depth and blister cells, in game units
	float4 burn2;    // the share of blister cells that blister, and how strongly the burn bends the light
	float4 suns[21]; // toward each sun, and its weight; the weights sum to 1
	float4 patch;    // how much the patches thin the tan, and their features per game unit
};
Texture2D diffuse : register(t0);
Texture2D<float2> accum : register(t3);
Texture2D alphas[32] : register(t4);
Texture2D<float4> positions : register(t36);  // the point of the body, and how far the armor the rays met is from the skin
StructuredBuffer<float2> grid : register(t37);
StructuredBuffer<float4> seeds : register(t38);   // per voxel: where its covered texels are, w 1 when it has any
StructuredBuffer<int> nearIn : register(t39);     // per voxel: the voxel of the nearest seed, or -1
Texture2D<uint> nearTexIn : register(t40);        // per texel: the nearest covered texel, x | y << 16, or ~0
StructuredBuffer<float2> distGrid : register(t41);  // per voxel: the armor's distance summed, and the texels that met armor
Texture2D<float2> crossIn : register(t42);         // per seed texel: where the tan line crosses, in texels from it
Texture2D<float4> burnSlopes : register(t43);      // per texel: the burn's slope along the texture's u and v, how far into a crack, 1 where the body is
Texture2D<float4> burnGradient : register(t44);    // per texel: the burn height's gradient over the body, in model space
RWByteAddressBuffer splat : register(u0);
RWStructuredBuffer<float2> gridOut : register(u1);
RWStructuredBuffer<float2> distOut : register(u2);
RWStructuredBuffer<float4> seedOut : register(u3);
RWStructuredBuffer<int> nearOut : register(u4);
RWTexture2D<uint> nearTexOut : register(u5);
RWTexture2D<float2> crossOut : register(u6);
RWTexture2D<uint2> blocksOut : register(u7);       // the mask's BC4 blocks
RWTexture2D<uint4> blocks3Out : register(u7);      // a tan's or burn's BC3 blocks
SamplerState linearSampler : register(s0);
// Black under the alpha: the overlay darkens the skin by its alpha, whatever the tint
static const float kGrey = 65.0 / 255.0;

struct Node { float3 lo; int first; float3 hi; int count; };  // count < 0: children at first and first + 1
struct Tri { float4 a; float4 b; float4 c; float4 uvab; float4 uvc; };  // uvc.z: alpha texture or -1, uvc.w: the least alpha that shades
StructuredBuffer<Node> nodes : register(t1);
StructuredBuffer<Tri> tris : register(t2);

float AlphaOf(int a_texture, float2 a_uv)
{
	switch (a_texture) {
)";

		constexpr const char* kShadersTail = R"(	}
	return 1;
}

// The armor within the reach that shades most: how far along the ray, x -1 when none, and how much it shades, 0 to 1
float2 HitAt(float3 o, float3 d)
{
	float3 inv = 1.0 / d;
	int stack[48];
	int top = 0;
	stack[top++] = 0;
	float nearest = params.x;  // the nearest opaque hit; nothing past it counts
	float2 best = float2(-1, 0);
	[loop] while (top > 0) {
		Node n = nodes[stack[--top]];
		float3 t0 = (n.lo - o) * inv, t1 = (n.hi - o) * inv;
		float3 near = min(t0, t1), far = max(t0, t1);
		float enter = max(max(near.x, near.y), max(near.z, 0));
		float exit = min(min(far.x, far.y), min(far.z, nearest));
		if (enter > exit)
			continue;
		if (n.count < 0) {
			if (top < 46) {
				stack[top++] = n.first;
				stack[top++] = n.first + 1;
			}
			continue;
		}
		[loop] for (int k = 0; k < n.count; ++k) {
			Tri t = tris[n.first + k];
			float3 e1 = t.b.xyz - t.a.xyz, e2 = t.c.xyz - t.a.xyz;
			float3 p = cross(d, e2);
			float det = dot(e1, p);
			if (abs(det) < 1e-10)
				continue;
			float f = 1 / det;
			float3 s = o - t.a.xyz;
			float u = dot(s, p) * f;
			float3 q = cross(s, e1);
			float v = dot(d, q) * f;
			float dist = dot(e2, q) * f;
			if (u < 0 || v < 0 || u + v > 1 || dist < 0 || dist > nearest)
				continue;
			int alpha = (int)t.uvc.z;
			float2 uv = t.uvab.xy * (1 - u - v) + t.uvab.zw * u + t.uvc.xy * v;
			float shade = alpha < 0 ? 1 : saturate((AlphaOf(alpha, uv) - t.uvc.w) / max(1 - t.uvc.w, 0.001));
			if (shade <= 0)
				continue;
			if (shade > best.y || (shade == best.y && dist < best.x))
				best = float2(dist, shade);
			if (shade >= 1)
				nearest = dist;
		}
	}
	return best;
}

float Hash(float2 p)
{
	return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453);
}

// Value noise over the body, the same each bake: three octaves, 0 to 1
float NoiseHash(float3 p)
{
	p = frac(p * 0.3183099 + 0.1) * 17;
	return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float ValueNoise(float3 x)
{
	float3 i = floor(x), f = frac(x);
	f = f * f * (3 - 2 * f);
	return lerp(lerp(lerp(NoiseHash(i), NoiseHash(i + float3(1, 0, 0)), f.x), lerp(NoiseHash(i + float3(0, 1, 0)), NoiseHash(i + float3(1, 1, 0)), f.x), f.y),
		lerp(lerp(NoiseHash(i + float3(0, 0, 1)), NoiseHash(i + float3(1, 0, 1)), f.x), lerp(NoiseHash(i + float3(0, 1, 1)), NoiseHash(i + float3(1, 1, 1)), f.x), f.y), f.z);
}

float Fbm(float3 x)
{
	return (ValueNoise(x) * 0.5 + ValueNoise(x * 2.03 + 17.1) * 0.25 + ValueNoise(x * 4.11 + 41.7) * 0.125) / 0.875;
}

// Gradient noise over the body, -1 to 1 at most: organic where value noise is blocky
float3 GradientAt(float3 p)
{
	p = float3(dot(p, float3(127.1, 311.7, 74.7)), dot(p, float3(269.5, 183.3, 246.1)), dot(p, float3(113.5, 271.9, 124.6)));
	return frac(sin(p) * 43758.5453) * 2 - 1;
}

float GradientNoise(float3 x)
{
	float3 i = floor(x), f = frac(x);
	float3 u = f * f * f * (f * (f * 6 - 15) + 10);
	float c[8];
	[unroll] for (int k = 0; k < 8; ++k) {
		float3 o = float3(k & 1, (k >> 1) & 1, k >> 2);
		c[k] = dot(GradientAt(i + o), f - o);
	}
	return lerp(lerp(lerp(c[0], c[1], u.x), lerp(c[2], c[3], u.x), u.y), lerp(lerp(c[4], c[5], u.x), lerp(c[6], c[7], u.x), u.y), u.z);
}

// Four octaves, each twice as fine and half as strong
float GradientFbm(float3 x)
{
	return (GradientNoise(x) * 0.5 + GradientNoise(x * 2.02 + 13.7) * 0.25 + GradientNoise(x * 4.03 + 29.1) * 0.125 + GradientNoise(x * 8.05 + 51.3) * 0.0625) / 0.9375;
}

// Uneven tan: the fBm sampled where another fBm moves it, so patches flow rather than sit round; 0 thin to 1 full
float Patches(float3 p)
{
	float3 warp = float3(GradientFbm(p + 5.2), GradientFbm(p + 1.3), GradientFbm(p + 9.7));
	return smoothstep(-0.3, 0.3, GradientFbm(p + 1.5 * warp));
}

struct VIn { float3 pos : POSITION; float2 uv : TEXCOORD0; float3 normal : NORMAL; };
struct EOut { float4 pos : SV_Position; float3 at : TEXCOORD0; float3 normal : TEXCOORD1; };
EOut VSExposure(VIn i)
{
	EOut o;
	o.pos = float4(i.uv.x * 2 - 1, 1 - i.uv.y * 2, 0, 1);
	o.at = i.pos;
	o.normal = i.normal;
	return o;
}
// The share of the rays out of the skin, along its normal and in a cone round it, that no armor stops
struct ETargets { float2 exposure : SV_Target0; float4 at : SV_Target1; };
ETargets PSExposure(EOut i)
{
	float3 n = normalize(i.normal);
	float3 t = normalize(cross(n, abs(n.z) < 0.9 ? float3(0, 0, 1) : float3(1, 0, 0)));
	float3 b = cross(n, t);
	float3 o = i.at - n * params.y;
	// Line wobble: the rays start shifted along the skin by noise over the body, so the cast line does not follow the armor exactly
	if (noise.z > 0) {
		float3 p = i.at * noise.w;
		float3 shift = float3(Fbm(p), Fbm(p + 31.7), Fbm(p + 67.3)) - 0.5;
		o += (shift - n * dot(shift, n)) * 4 * noise.z;
	}
	// Fixed: one ray along the normal, the rest on the cone's rim. Jittered: spread over the cone's disc, turned at random per texel
	int count = (int)params.w;
	// Turned by noise over the body rather than per texel, so neighbours agree and the line is not speckled
	float turn = soft.w > 0 ? Fbm(i.at * 0.5) * 12.566371 : 0;
	float open = 0, hitSum = 0;
	int hits = 0;
	[loop] for (int r = 0; r < count; ++r) {
		float3 d = n;
		if (soft.w > 0) {
			float a = r * 2.399963 + turn;
			d = normalize(n + (t * cos(a) + b * sin(a)) * (sqrt((r + 0.5) / count) * soft.z));
		} else if (r > 0) {
			float a = (r - 1) * 6.283185 / (count - 1);
			d = normalize(n + (t * cos(a) + b * sin(a)) * soft.z);
		}
		float2 hit = HitAt(o, d);
		if (hit.x < 0) {
			open += 1;
		} else {
			// Faded: full shade where the armor touches the skin, none at the reach; see-through armor shades by its alpha
			float fade = sunMode.y != 0 ? saturate(max(hit.x - params.y, 0) / max(params.x - params.y, 0.001)) : 0;
			open += 1 - hit.y * (1 - fade);
			hitSum += max(hit.x - params.y, 0);
			++hits;
		}
	}
	// The suns are not traced: each only weighs how much the skin faces it, a floor keeping skin turned from all of them from going black
	float facing = 1;
	if (sunMode.x != 0) {
		facing = 0;
		[unroll] for (int s = 0; s < 21; ++s) {
			float f = 0.3 + 0.7 * saturate(dot(n, suns[s].xyz));
			facing = sunMode.x == 1 ? facing + suns[s].w * f : max(facing, f);
		}
	}
	ETargets result;
	result.exposure = float2(open / params.w * facing, 1);
	result.at = float4(i.at, hits > 0 ? max(hitSum / hits, 0.001) : 0);
	return result;
}

)" R"(
int VoxelOf(int3 v)
{
	v = clamp(v, 0, gridSize.xyz - 1);
	return (v.z * gridSize.y + v.y) * gridSize.x + v.x;
}

int3 VoxelAt(int i)
{
	return int3(i % gridSize.x, (i / gridSize.x) % gridSize.y, i / (gridSize.x * gridSize.y));
}

bool InGrid(int3 v)
{
	return all(v >= 0) && all(v < gridSize.xyz);
}

// Each texel added into the voxel its point of the body falls in, in fixed point: its exposure, the armor's distance when
// its rays met armor, and where it is in the voxel when it is covered
[numthreads(8, 8, 1)]
void CSSplat(uint3 id : SV_DispatchThreadID)
{
	float2 e = accum.Load(int3(id.xy, 0));
	if (e.y <= 0)
		return;
	float4 p = positions.Load(int3(id.xy, 0));
	float3 g = (p.xyz - gridLo.xyz) * gridLo.w;
	int3 v = clamp(int3(floor(g)), 0, gridSize.xyz - 1);
	uint at = VoxelOf(v) * 32;
	splat.InterlockedAdd(at, (uint)(saturate(e.x) * 4096 + 0.5));
	splat.InterlockedAdd(at + 4, 1);
	if (p.w > 0) {
		splat.InterlockedAdd(at + 8, (uint)(p.w * 64 + 0.5));
		splat.InterlockedAdd(at + 12, 1);
	}
	if (e.x < 0.5) {
		float3 f = saturate(g - v);
		splat.InterlockedAdd(at + 16, 1);
		splat.InterlockedAdd(at + 20, (uint)(f.x * 1024));
		splat.InterlockedAdd(at + 24, (uint)(f.y * 1024));
		splat.InterlockedAdd(at + 28, (uint)(f.z * 1024));
	}
}

[numthreads(64, 1, 1)]
void CSUnpack(uint3 id : SV_DispatchThreadID)
{
	int i = (int)id.x;
	if (i >= gridSize.x * gridSize.y * gridSize.z)
		return;
	uint at = i * 32;
	gridOut[i] = float2(splat.Load(at) / 4096.0, splat.Load(at + 4));
	distOut[i] = float2(splat.Load(at + 8) / 64.0, splat.Load(at + 12));
	uint covered = splat.Load(at + 16);
	float3 f = covered > 0 ? float3(splat.Load(at + 20), splat.Load(at + 24), splat.Load(at + 28)) / (1024.0 * covered) : 0;
	seedOut[i] = float4(gridLo.xyz + (VoxelAt(i) + f) / gridLo.w, covered > 0 ? 1 : 0);
}

// Jump flood over the voxels: each learns the nearest covered voxel's seed, from neighbours a step away
[numthreads(64, 1, 1)]
void CSSeedInit(uint3 id : SV_DispatchThreadID)
{
	int i = (int)id.x;
	if (i < gridSize.x * gridSize.y * gridSize.z)
		nearOut[i] = seeds[i].w > 0 ? i : -1;
}

[numthreads(64, 1, 1)]
void CSJump(uint3 id : SV_DispatchThreadID)
{
	int i = (int)id.x;
	if (i >= gridSize.x * gridSize.y * gridSize.z)
		return;
	int3 v = VoxelAt(i);
	float3 here = gridLo.xyz + (v + 0.5) / gridLo.w;
	int best = nearIn[i];
	float bestD = best >= 0 ? distance(seeds[best].xyz, here) : 1e30;
	[loop] for (int k = 0; k < 27; ++k) {
		int3 w = v + (int3(k % 3, (k / 3) % 3, k / 9) - 1) * jump.x;
		if (!InGrid(w))
			continue;
		int c = nearIn[VoxelOf(w)];
		if (c < 0)
			continue;
		float d = distance(seeds[c].xyz, here);
		if (d < bestD) {
			best = c;
			bestD = d;
		}
	}
	nearOut[i] = best;
}

// Jump flood over the texels: each learns the nearest covered texel on the tan line, which keeps where between it and its
// exposed neighbours the exposure crosses a half
[numthreads(8, 8, 1)]
void CSTexInit(uint3 id : SV_DispatchThreadID)
{
	int2 at = int2(id.xy);
	float2 e = accum.Load(int3(at, 0));
	uint seed = 0xFFFFFFFF;
	float2 crossing = 0;
	if (e.y > 0 && e.x < 0.5) {
		float2 sum = 0;
		int count = 0;
		[unroll] for (int k = 0; k < 4; ++k) {
			int2 o = k == 0 ? int2(1, 0) : k == 1 ? int2(-1, 0) : k == 2 ? int2(0, 1) : int2(0, -1);
			int2 w = at + o;
			if (any(w < 0) || any(w >= jump.y))
				continue;
			float2 b = accum.Load(int3(w, 0));
			if (b.y > 0 && b.x >= 0.5) {
				sum += o * ((0.5 - e.x) / (b.x - e.x));
				++count;
			}
		}
		if (count > 0) {
			seed = id.x | (id.y << 16);
			crossing = sum / count;
		}
	}
	nearTexOut[at] = seed;
	crossOut[at] = crossing;
}

[numthreads(8, 8, 1)]
void CSTexJump(uint3 id : SV_DispatchThreadID)
{
	int2 at = int2(id.xy);
	uint best = nearTexIn[at];
	float bestD = 1e30;
	if (best != 0xFFFFFFFF) {
		float2 d = float2(int(best & 0xFFFF), int(best >> 16)) - at;
		bestD = dot(d, d);
	}
	[loop] for (int k = 0; k < 9; ++k) {
		int2 w = at + (int2(k % 3, k / 3) - 1) * jump.x;
		if (any(w < 0) || any(w >= jump.y))
			continue;
		uint c = nearTexIn[w];
		if (c == 0xFFFFFFFF)
			continue;
		float2 d = float2(int(c & 0xFFFF), int(c >> 16)) - at;
		if (dot(d, d) < bestD) {
			best = c;
			bestD = dot(d, d);
		}
	}
	nearTexOut[at] = best;
}

// A gaussian along one axis over exposure and texel count both, so empty voxels count for nothing
[numthreads(64, 1, 1)]
void CSBlur(uint3 id : SV_DispatchThreadID)
{
	int i = (int)id.x;
	if (i >= gridSize.x * gridSize.y * gridSize.z)
		return;
	int3 v = int3(i % gridSize.x, (i / gridSize.x) % gridSize.y, i / (gridSize.x * gridSize.y));
	int3 axis = int3(gridSize.w == 0, gridSize.w == 1, gridSize.w == 2);
	int stride = dot(axis, int3(1, gridSize.x, gridSize.x * gridSize.y));
	int along = dot(v, axis), length = dot(gridSize.xyz, axis);
	int reach = (int)blur.y;
	float2 sum = 0;
	[loop] for (int k = -reach; k <= reach; ++k) {
		int at = along + k;
		if (at >= 0 && at < length)
			sum += grid[i + k * stride] * exp(-k * k / (2 * blur.x * blur.x));
	}
	gridOut[i] = sum;
}

float4 VSFull(uint id : SV_VertexID) : SV_Position
{
	float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float2 GridAt(StructuredBuffer<float2> a_grid, float3 a_at)
{
	float3 g = (a_at - gridLo.xyz) * gridLo.w - 0.5;
	int3 base = int3(floor(g));
	float3 f = g - base;
	float2 sum = 0;
	[unroll] for (int k = 0; k < 8; ++k) {
		int3 o = int3(k & 1, (k >> 1) & 1, k >> 2);
		float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (o.z ? f.z : 1 - f.z);
		sum += a_grid[VoxelOf(base + o)] * w;
	}
	return sum;
}

// Where the tan line crosses near a seed texel, on the body: between its point and its neighbours' along the texture
float3 CrossingOf(int2 a_seed)
{
	float2 o = crossIn.Load(int3(a_seed, 0));
	float3 here = positions.Load(int3(a_seed, 0)).xyz;
	float3 alongX = positions.Load(int3(a_seed + int2(o.x < 0 ? -1 : 1, 0), 0)).xyz - here;
	float3 alongY = positions.Load(int3(a_seed + int2(0, o.y < 0 ? -1 : 1), 0)).xyz - here;
	return here + alongX * abs(o.x) + alongY * abs(o.y);
}

// How far into the feather's width the tan has come: linear, an S, fast at the line, or slow at it
float Fade(float x)
{
	x = saturate(x);
	int curve = (int)feather.x;
	return curve == 0 ? x : curve == 1 ? x * x * (3 - 2 * x) : curve == 2 ? 1 - (1 - x) * (1 - x) : x * x;
}

// A covered texel's exposure softened, read at its point of the body so both sides of a UV seam agree:
// 1 the grid's blur, 2 the blur where it is darker only, 3 and 4 a fade by the distance to the nearest covered skin over
// the body or the texture, 5 a blur as wide as the armor is far from the skin times the cone's spread
// The texels round this one, weighted by how far apart they are over the body; a window of at most 17 by 17, strided past that
float TextureBlur(int2 at, float3 p, float sigma, float e)
{
	float3 right = positions.Load(int3(min(at + int2(1, 0), jump.y - 1), 0)).xyz;
	float3 down = positions.Load(int3(min(at + int2(0, 1), jump.y - 1), 0)).xyz;
	float texel = max(min(distance(right, p), distance(down, p)), 1e-4);
	int reach = (int)ceil(2.5 * sigma / texel);
	int stride = max((reach + 7) / 8, 1);
	reach = min(reach, 8 * stride);
	float2 sum = 0;
	[loop] for (int y = -reach; y <= reach; y += stride) {
		[loop] for (int x = -reach; x <= reach; x += stride) {
			int2 w = at + int2(x, y);
			if (any(w < 0) || any(w >= jump.y))
				continue;
			float2 a = accum.Load(int3(w, 0));
			if (a.y <= 0)
				continue;
			float d = distance(positions.Load(int3(w, 0)).xyz, p);
			sum += float2(a.x, 1) * exp(-d * d / (2 * sigma * sigma));
		}
	}
	return sum.y > 0 ? sum.x / sum.y : e;
}

float2 PSSmooth(float4 pos : SV_Position) : SV_Target
{
	int2 at = int2(pos.xy);
	float2 here = accum.Load(int3(at, 0));
	if (here.y <= 0)
		return 0;
	float3 p = positions.Load(int3(at, 0)).xyz;
	int mode = (int)soft.x;
	float e = here.x;
	if (mode == 1 || mode == 2) {
		float2 s = GridAt(grid, p);
		float blurred = s.y > 0 ? s.x / s.y : e;
		e = mode == 1 ? blurred : min(e, blurred);
	} else if (mode == 3) {
		int3 v = int3(floor((p - gridLo.xyz) * gridLo.w));
		float d = 1e30;
		[loop] for (int k = 0; k < 27; ++k) {
			int3 w = v + int3(k % 3, (k / 3) % 3, k / 9) - 1;
			int c = InGrid(w) ? nearIn[VoxelOf(w)] : -1;
			if (c >= 0)
				d = min(d, distance(seeds[c].xyz, p));
		}
		e *= Fade(d / soft.y);
	} else if (mode == 4) {
		// The nearest crossing over the body among the seeds this texel and its neighbours found: the flood measures in the
		// texture, the fade over the body, so one texel's seed alone can be the wrong one where the texture stretches
		float d = 1e30;
		int2 seed = 0;
		[loop] for (int k = 0; k < 25; ++k) {
			int2 w = at + int2(k % 5, k / 5) - 2;
			if (any(w < 0) || any(w >= jump.y))
				continue;
			uint c = nearTexIn[w];
			if (c == 0xFFFFFFFF)
				continue;
			int2 s = int2(c & 0xFFFF, c >> 16);
			float dc = distance(CrossingOf(s), p);
			if (dc < d) {
				d = dc;
				seed = s;
			}
		}
		if (d < 1e29) {
			float2 o = crossIn.Load(int3(seed, 0));
			float3 here = positions.Load(int3(seed, 0)).xyz;
			float width = soft.y;
			// No wider than the armor's distance times the cone's spread: a tight piece leaves a sharp line
			if (feather.y > 0) {
				float cloth = positions.Load(int3(seed, 0)).w;
				width = min(width, max(cloth * soft.z, 0.01));
			}
			// No wider than the covered line is thick: walked across it from the seed, away from the crossing
			if (feather.z > 0 && length(o) > 1e-5) {
				float2 step = -normalize(o);
				float2 walk = seed + 0.5;
				int2 last = seed;
				[loop] for (int k = 0; k < 128; ++k) {
					walk += step;
					int2 w = int2(floor(walk));
					if (any(w < 0) || any(w >= jump.y))
						break;
					float2 b = accum.Load(int3(w, 0));
					if (b.y <= 0 || b.x >= 0.5)
						break;
					last = w;
				}
				width = min(width, max(distance(positions.Load(int3(last, 0)).xyz, here), 0.01));
			}
			e *= Fade(d / width);
		}
	} else if (mode == 5) {
		// As wide as the armor is far from the skin times the cone's spread, between the least width and the width, over the texture
		float2 cloth = GridAt(distGrid, p);
		float sigma = min(max(cloth.y > 0 ? cloth.x / cloth.y * soft.z : 0, feather.w), soft.y);
		if (sigma > 0.01)
			e = TextureBlur(at, p, sigma, e);
	} else if (mode == 6) {
		e = TextureBlur(at, p, soft.y, e);
	}
	// The edge wobbled by noise over the body: only where the tan is part way, so the line moves and solid skin stays,
	// further on a wide fade than on a sharp one
	if (noise.x > 0)
		e = saturate(e + (Fbm(p * noise.y) - 0.5) * 8 * noise.x * e * (1 - e));
	// Patches thin the tan in places, times what reaches the skin, so untanned skin stays as it is
	if (patch.x > 0)
		e *= lerp(1 - patch.x, 1, Patches(p * patch.y));
	return float2(e, 1);
}

// Covered texels as the mesh blur left them; empty ones round the islands filled from their covered neighbours
float4 PSResolve(float4 pos : SV_Position) : SV_Target
{
	int2 at = int2(pos.xy);
	float2 here = accum.Load(int3(at, 0));
	if (here.y > 0)
		return (saturate(here.x) * params.z).xxxx;
	float sum = 0, weight = 0;
	[loop] for (int y = -6; y <= 6; ++y)
		[loop] for (int x = -6; x <= 6; ++x) {
			float2 b = accum.Load(int3(at + int2(x, y) * 2, 0));
			float w = exp(-(x * x + y * y) / 18.0) * b.y;
			sum += b.x * w;
			weight += w;
		}
	return (weight > 0 ? saturate(sum / weight) * params.z : 0).xxxx;
}

// 16 values as a BC4 block: the brightest and darkest, the rest at the nearest of eight steps between
uint2 BC4Block(float v[16])
{
	float lo = 1, hi = 0;
	[unroll] for (int i = 0; i < 16; ++i) {
		lo = min(lo, v[i]);
		hi = max(hi, v[i]);
	}
	uint r0 = (uint)round(hi * 255), r1 = (uint)round(lo * 255);
	uint bitsLo = 0, bitsHi = 0;
	if (r0 > r1) {
		[unroll] for (int j = 0; j < 16; ++j) {
			uint k = (uint)clamp(round(((float)r0 - v[j] * 255) / (float)(r0 - r1) * 7), 0, 7);
			uint index = k == 0 ? 0 : k == 7 ? 1 : k + 1;
			uint b = j * 3;
			if (b < 32)
				bitsLo |= index << b;
			if (b + 3 > 32)
				bitsHi |= b >= 32 ? index << (b - 32) : index >> (32 - b);
		}
	}
	return uint2(r0 | r1 << 8 | bitsLo << 16, bitsLo >> 16 | bitsHi << 16);
}

// One 4x4 block of the resolved mask as BC4
[numthreads(8, 8, 1)]
void CSEncode(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy * 4 >= (uint)jump.y))
		return;
	float v[16];
	[unroll] for (int i = 0; i < 16; ++i)
		v[i] = diffuse.Load(int3(id.xy * 4 + int2(i % 4, i / 4), 0)).r;
	blocksOut[id.xy] = BC4Block(v);
}

)" R"(
uint Pack565(float3 a_colour)
{
	uint3 q = (uint3)round(saturate(a_colour) * float3(31, 63, 31));
	return q.r << 11 | q.g << 5 | q.b;
}

float3 Unpack565(uint a_packed)
{
	return float3((a_packed >> 11) & 31, (a_packed >> 5) & 63, a_packed & 31) / float3(31, 63, 31);
}

// One 4x4 block of a tan or burn as BC3: alpha as BC4, colour along its box's diagonal, inset a sixteenth, at four steps
[numthreads(8, 8, 1)]
void CSEncodeBC3(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy * 4 >= (uint)jump.y))
		return;
	float4 t[16];
	float a[16];
	float3 lo = 1, hi = 0;
	[unroll] for (int i = 0; i < 16; ++i) {
		t[i] = diffuse.Load(int3(id.xy * 4 + int2(i % 4, i / 4), 0));
		a[i] = t[i].a;
		lo = min(lo, t[i].rgb);
		hi = max(hi, t[i].rgb);
	}
	float3 inset = (hi - lo) / 16;
	uint c0 = Pack565(hi - inset), c1 = Pack565(lo + inset);
	if (c0 < c1) {
		uint swap = c0;
		c0 = c1;
		c1 = swap;
	}
	uint bits = 0;
	if (c0 > c1) {
		float3 e0 = Unpack565(c0), d = Unpack565(c1) - e0;
		float dd = max(dot(d, d), 1e-8);
		[unroll] for (int j = 0; j < 16; ++j) {
			uint k = (uint)round(saturate(dot(t[j].rgb - e0, d) / dd) * 3);
			uint index = k == 0 ? 0 : k == 3 ? 1 : k + 1;
			bits |= index << (j * 2);
		}
	}
	blocks3Out[id.xy] = uint4(BC4Block(a), c0 | c1 << 16, bits);
}

)" R"(
// BC7 mode 6, the only mode written: one subset, RGBA endpoints of 7 bits and a p-bit each, 4-bit indices
static const uint kWeights4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

void PutBits(inout uint a_block[4], inout uint a_at, uint a_value, uint a_count)
{
	uint word = a_at >> 5, shift = a_at & 31;
	uint masked = a_value & ((1u << a_count) - 1);
	a_block[word] |= masked << shift;
	if (shift + a_count > 32)
		a_block[word + 1] |= masked >> (32 - shift);
	a_at += a_count;
}

// An endpoint, 0 to 255 a channel, as 7 bits and the p-bit that decodes nearest
void QuantizeBC7(float4 a_e, out uint4 a_c, out uint a_p)
{
	float best = 1e30;
	a_c = 0;
	a_p = 0;
	[unroll] for (uint p = 0; p < 2; ++p) {
		uint4 c = (uint4)clamp(round((a_e - p) / 2), 0, 127);
		float4 d = (float4)(c * 2 + p) - a_e;
		float err = dot(d, d);
		if (err < best) {
			best = err;
			a_c = c;
			a_p = p;
		}
	}
}

// Each texel's nearest of the 16 colours the endpoints make; the error summed
float IndicesBC7(float4 a_px[16], uint4 a_c0, uint a_p0, uint4 a_c1, uint a_p1, out uint a_idx[16])
{
	float4 e0 = (float4)(a_c0 * 2 + a_p0), e1 = (float4)(a_c1 * 2 + a_p1);
	float4 palette[16];
	[unroll] for (uint k = 0; k < 16; ++k)
		palette[k] = floor(((64 - kWeights4[k]) * e0 + kWeights4[k] * e1 + 32) / 64);
	float total = 0;
	[loop] for (uint i = 0; i < 16; ++i) {
		float best = 1e30;
		uint at = 0;
		[unroll] for (uint j = 0; j < 16; ++j) {
			float4 d = palette[j] - a_px[i];
			float err = dot(d, d);
			if (err < best) {
				best = err;
				at = j;
			}
		}
		a_idx[i] = at;
		total += best;
	}
	return total;
}

// BC7 mode 5: colour and alpha apart, for blocks whose alpha does not follow their colour: 7-bit colour and 8-bit alpha
// endpoints, 2-bit indices each
static const uint kWeights2[4] = { 0, 21, 43, 64 };

// Each texel's nearest of the four colours, or alphas (a_bAlpha), the endpoints make; the error summed
float Indices2BC7(float4 a_px[16], float4 a_e0, float4 a_e1, bool a_bAlpha, out uint a_idx[16])
{
	float4 palette[4];
	[unroll] for (uint k = 0; k < 4; ++k)
		palette[k] = floor(((64 - kWeights2[k]) * a_e0 + kWeights2[k] * a_e1 + 32) / 64);
	float4 mask = a_bAlpha ? float4(0, 0, 0, 1) : float4(1, 1, 1, 0);
	float total = 0;
	[loop] for (uint i = 0; i < 16; ++i) {
		float best = 1e30;
		uint at = 0;
		[unroll] for (uint j = 0; j < 4; ++j) {
			float4 d = (palette[j] - a_px[i]) * mask;
			float err = dot(d, d);
			if (err < best) {
				best = err;
				at = j;
			}
		}
		a_idx[i] = at;
		total += best;
	}
	return total;
}

// Mode 5 for the block: its packed bits, and the error it leaves
float EncodeMode5(float4 a_px[16], float4 a_mean, out uint a_block[4])
{
	// Colour along its main axis, refit once
	float3x3 cov = 0;
	[unroll] for (int i = 0; i < 16; ++i) {
		float3 d = a_px[i].rgb - a_mean.rgb;
		cov[0] += d.x * d;
		cov[1] += d.y * d;
		cov[2] += d.z * d;
	}
	float3 axis = float3(0.5, 0.6, 0.4);
	[unroll] for (int k = 0; k < 8; ++k) {
		axis = mul(cov, axis);
		float len = length(axis);
		axis = len > 1e-6 ? axis / len : 0;
	}
	float tMin = 0, tMax = 0, aMin = 255, aMax = 0;
	[unroll] for (int m = 0; m < 16; ++m) {
		float t = dot(a_px[m].rgb - a_mean.rgb, axis);
		tMin = min(tMin, t);
		tMax = max(tMax, t);
		aMin = min(aMin, a_px[m].a);
		aMax = max(aMax, a_px[m].a);
	}
	uint3 c0 = (uint3)clamp(round(clamp(a_mean.rgb + axis * tMin, 0, 255) / 2), 0, 127);
	uint3 c1 = (uint3)clamp(round(clamp(a_mean.rgb + axis * tMax, 0, 255) / 2), 0, 127);
	uint cIdx[16];
	float colourErr = Indices2BC7(a_px, float4(c0 * 2 + (c0 >> 6), 0), float4(c1 * 2 + (c1 >> 6), 0), false, cIdx);
	float a = 0, b = 0, c = 0;
	float3 x0 = 0, x1 = 0;
	[unroll] for (int n = 0; n < 16; ++n) {
		float w = kWeights2[cIdx[n]] / 64.0;
		a += (1 - w) * (1 - w);
		b += (1 - w) * w;
		c += w * w;
		x0 += (1 - w) * a_px[n].rgb;
		x1 += w * a_px[n].rgb;
	}
	float det = a * c - b * b;
	if (abs(det) > 1e-6) {
		uint3 r0 = (uint3)clamp(round(clamp((c * x0 - b * x1) / det, 0, 255) / 2), 0, 127);
		uint3 r1 = (uint3)clamp(round(clamp((a * x1 - b * x0) / det, 0, 255) / 2), 0, 127);
		uint refit[16];
		float refitErr = Indices2BC7(a_px, float4(r0 * 2 + (r0 >> 6), 0), float4(r1 * 2 + (r1 >> 6), 0), false, refit);
		if (refitErr < colourErr) {
			c0 = r0;
			c1 = r1;
			colourErr = refitErr;
			[unroll] for (int r = 0; r < 16; ++r)
				cIdx[r] = refit[r];
		}
	}

	// Alpha between its own least and most
	uint a0 = (uint)aMin, a1 = (uint)aMax;
	uint aIdx[16];
	float alphaErr = Indices2BC7(a_px, float4(0, 0, 0, a0), float4(0, 0, 0, a1), true, aIdx);

	// Each first index's top bit is left out: endpoints swapped and indices turned round when it is set
	if (cIdx[0] >= 2) {
		uint3 t = c0;
		c0 = c1;
		c1 = t;
		[unroll] for (int s = 0; s < 16; ++s)
			cIdx[s] = 3 - cIdx[s];
	}
	if (aIdx[0] >= 2) {
		uint t = a0;
		a0 = a1;
		a1 = t;
		[unroll] for (int s = 0; s < 16; ++s)
			aIdx[s] = 3 - aIdx[s];
	}

	a_block[0] = 0;
	a_block[1] = 0;
	a_block[2] = 0;
	a_block[3] = 0;
	uint at = 0;
	PutBits(a_block, at, 1u << 5, 6);
	PutBits(a_block, at, 0, 2);
	[unroll] for (int ch = 0; ch < 3; ++ch) {
		PutBits(a_block, at, c0[ch], 7);
		PutBits(a_block, at, c1[ch], 7);
	}
	PutBits(a_block, at, a0, 8);
	PutBits(a_block, at, a1, 8);
	PutBits(a_block, at, cIdx[0], 1);
	[unroll] for (int q = 1; q < 16; ++q)
		PutBits(a_block, at, cIdx[q], 2);
	PutBits(a_block, at, aIdx[0], 1);
	[unroll] for (int q2 = 1; q2 < 16; ++q2)
		PutBits(a_block, at, aIdx[q2], 2);
	return colourErr + alphaErr;
}

// One 4x4 block of a mip (jump.z) of the drawn texture, jump.y on a side, as BC7: mode 6 or mode 5, whichever does better
[numthreads(8, 8, 1)]
void CSEncodeBC7(uint3 id : SV_DispatchThreadID)
{
	uint side = (uint)jump.y;
	if (any(id.xy * 4 >= side))
		return;
	float4 px[16];
	float4 mean = 0;
	[unroll] for (int i = 0; i < 16; ++i) {
		uint2 at = min(id.xy * 4 + uint2(i % 4, i / 4), side - 1);
		px[i] = round(saturate(diffuse.Load(int3(at, jump.z))) * 255);
		mean += px[i];
	}
	mean /= 16;
	float4x4 cov = 0;
	[unroll] for (int j = 0; j < 16; ++j) {
		float4 d = px[j] - mean;
		cov[0] += d.x * d;
		cov[1] += d.y * d;
		cov[2] += d.z * d;
		cov[3] += d.w * d;
	}
	float4 axis = float4(0.5, 0.6, 0.4, 0.3);
	[unroll] for (int k = 0; k < 8; ++k) {
		axis = mul(cov, axis);
		float len = length(axis);
		axis = len > 1e-6 ? axis / len : 0;
	}
	float tMin = 0, tMax = 0;
	[unroll] for (int m = 0; m < 16; ++m) {
		float t = dot(px[m] - mean, axis);
		tMin = min(tMin, t);
		tMax = max(tMax, t);
	}
	uint4 c0, c1;
	uint p0, p1;
	QuantizeBC7(clamp(mean + axis * tMin, 0, 255), c0, p0);
	QuantizeBC7(clamp(mean + axis * tMax, 0, 255), c1, p1);
	uint idx[16];
	float err = IndicesBC7(px, c0, p0, c1, p1, idx);

	// Least squares endpoints for those indices, kept when they do better
	float a = 0, b = 0, c = 0;
	float4 x0 = 0, x1 = 0;
	[unroll] for (int n = 0; n < 16; ++n) {
		float w = kWeights4[idx[n]] / 64.0;
		a += (1 - w) * (1 - w);
		b += (1 - w) * w;
		c += w * w;
		x0 += (1 - w) * px[n];
		x1 += w * px[n];
	}
	float det = a * c - b * b;
	if (abs(det) > 1e-6) {
		uint4 r0, r1;
		uint q0, q1;
		QuantizeBC7(clamp((c * x0 - b * x1) / det, 0, 255), r0, q0);
		QuantizeBC7(clamp((a * x1 - b * x0) / det, 0, 255), r1, q1);
		uint refit[16];
		float refitErr = IndicesBC7(px, r0, q0, r1, q1, refit);
		if (refitErr < err) {
			err = refitErr;
			c0 = r0;
			c1 = r1;
			p0 = q0;
			p1 = q1;
			[unroll] for (int r = 0; r < 16; ++r)
				idx[r] = refit[r];
		}
	}

	// The first index's top bit is left out, so it has to be under 8: the endpoints swapped and the indices turned round when not
	if (idx[0] >= 8) {
		uint4 tc = c0;
		c0 = c1;
		c1 = tc;
		uint tp = p0;
		p0 = p1;
		p1 = tp;
		[unroll] for (int s = 0; s < 16; ++s)
			idx[s] = 15 - idx[s];
	}

	uint block[4] = { 0, 0, 0, 0 };
	uint at = 0;
	PutBits(block, at, 1u << 6, 7);
	[unroll] for (int ch = 0; ch < 4; ++ch) {
		PutBits(block, at, c0[ch], 7);
		PutBits(block, at, c1[ch], 7);
	}
	PutBits(block, at, p0, 1);
	PutBits(block, at, p1, 1);
	PutBits(block, at, idx[0], 3);
	[unroll] for (int q = 1; q < 16; ++q)
		PutBits(block, at, idx[q], 4);

	// Mode 5 where the alpha does not follow the colour and it does better, as a tan's mask under its skin colour
	uint block5[4];
	if (EncodeMode5(px, mean, block5) < err) {
		[unroll] for (int w = 0; w < 4; ++w)
			block[w] = block5[w];
	}
	blocks3Out[id.xy] = uint4(block[0], block[1], block[2], block[3]);
}

// One outfit's exposure, the least its pieces' masks (at t4 on, jump.x of them) give, at its outfit's tan, added into the actor's tan
float4 PSCompose(float4 pos : SV_Position) : SV_Target
{
	float e = 1;
	[unroll] for (int i = 0; i < 32; ++i)
		if (i < jump.x)
			e = min(e, alphas[i].Load(int3(pos.xy, 0)).r);
	return float4(kGrey, kGrey, kGrey, e * params.x);
}

// The engine's skin tint, a soft light: the colour a skin texel x shows under the tone s
float3 Toned(float3 x, float3 s)
{
	return x * x + 2 * s * x * (1 - x);
}

// The texel that shows as y under the tone s: Toned's inverse, which rises with x for any tone
float3 Untoned(float3 y, float3 s)
{
	float3 a = 1 - 2 * s;
	float3 safe = abs(a) < 1e-4 ? 1e-4 : a;
	return saturate(abs(a) < 1e-4 ? y : (sqrt(max(s * s + a * y, 0)) - s) / safe);
}

// A skin with the tan in it, square whatever the skin's shape: by the tan's alpha (t4), the texel that under the actor's tone
// (gridLo.xyz) shows as the skin would under the tan's (params.xyz); its own alpha kept
float4 PSSkinTan(float4 pos : SV_Position) : SV_Target
{
	float4 skin = diffuse.SampleLevel(linearSampler, pos.xy / jump.y, 0);
	float tan = alphas[0].SampleLevel(linearSampler, pos.xy / jump.y, 0).a;
	float3 shown = lerp(Toned(skin.rgb, gridLo.xyz), Toned(skin.rgb, params.xyz), tan);
	return float4(Untoned(shown, gridLo.xyz), skin.a);
}

// One outfit's pieces' masks (at t4 on, jump.x of them) as one mask, the least they give
float4 PSCombine(float4 pos : SV_Position) : SV_Target
{
	float e = 1;
	[unroll] for (int i = 0; i < 32; ++i)
		if (i < jump.x)
			e = min(e, alphas[i].Load(int3(pos.xy, 0)).r);
	return e.xxxx;
}

// The skin's diffuse under the tan, at the mip that fits the tan's side; its alpha left to the masks
float4 PSSkin(float4 pos : SV_Position) : SV_Target
{
	uint width, height, levels;
	diffuse.GetDimensions(0, width, height, levels);
	float lod = max(log2(width / (float)jump.y), 0);
	return float4(diffuse.SampleLevel(linearSampler, pos.xy / jump.y, lod).rgb, 0);
}

float3 Hash3(float3 p)
{
	p = frac(p * float3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return frac((p.xxy + p.yxx) * p.zyx);
}

// Cells over the body, one jittered point each: the nearest point's distance, the second nearest's, and a number for the nearest's cell
float3 Cells(float3 x)
{
	float3 i = floor(x), f = frac(x);
	float f1 = 8, f2 = 8, id = 0;
	[unroll] for (int k = 0; k < 27; ++k) {
		float3 o = float3(k % 3, (k / 3) % 3, k / 9) - 1;
		float3 h = Hash3(i + o);
		float d = length(o + h - f);
		if (d < f1) {
			f2 = f1;
			f1 = d;
			id = h.x;
		} else {
			f2 = min(f2, d);
		}
	}
	return float3(f1, f2, id);
}

// The burnt skin's height over the body, in game units: cracks along the cells' borders, bent by noise, blisters in some small cells, roughness
float BurnHeight(float3 p, out float crack)
{
	float3 warp = float3(Fbm(p / burn.x), Fbm(p / burn.x + 19.1), Fbm(p / burn.x + 47.3)) - 0.5;
	float3 c = Cells(p / burn.x + warp * 0.8);
	float edge = (c.y - c.x) * burn.x / max(burn.y, 1e-4);
	crack = exp(-edge * edge);
	float h = -crack * burn.z;
	float3 b = Cells(p / burn.w);
	if (b.z < burn2.x)
		h += pow(saturate(1 - b.x * b.x / 0.16), 1.5) * burn.z * 0.8;
	return h + (Fbm(p * 4 / burn.w) - 0.5) * burn.z * 0.3;
}

struct BurnOut
{
	float4 slopes : SV_Target0;
	float4 gradient : SV_Target1;
};

// The burn's slopes along the texture's u and v, from its height over the body, so they agree across the texture's seams; and
// its gradient in model space, for a model-space normal map
BurnOut PSBurn(EOut i)
{
	float3 n = normalize(i.normal);
	float3 alongU = ddx(i.at), alongV = ddy(i.at);
	float crack, unused;
	BurnHeight(i.at, crack);
	const float e = 0.01;
	float3 g = float3(BurnHeight(i.at + float3(e, 0, 0), unused) - BurnHeight(i.at - float3(e, 0, 0), unused),
		BurnHeight(i.at + float3(0, e, 0), unused) - BurnHeight(i.at - float3(0, e, 0), unused),
		BurnHeight(i.at + float3(0, 0, e), unused) - BurnHeight(i.at - float3(0, 0, e), unused)) / (2 * e);
	g -= n * dot(g, n);
	float u = dot(alongU, alongU) > 0 ? dot(g, normalize(alongU)) : 0;
	float v = dot(alongV, alongV) > 0 ? dot(g, normalize(alongV)) : 0;
	BurnOut o;
	o.slopes = float4(u, v, crack, 1);
	o.gradient = float4(g, 1);
	return o;
}

// A skin's normal map with the burn in it, square whatever the skin's shape: where tanned, the skin's own normal tilted by the
// burn, along the body's gradient for a model-space map (jump.z 1, stored x z y) or by the slopes for a tangent-space one
float4 PSSkinBurn(float4 pos : SV_Position) : SV_Target
{
	float2 uv = pos.xy / jump.y;
	float4 skin = diffuse.SampleLevel(linearSampler, uv, 0);
	float4 s = burnSlopes.SampleLevel(linearSampler, uv, 0);
	float k = s.w > 0.5 ? alphas[0].SampleLevel(linearSampler, uv, 0).a * burn2.y : 0;
	if (jump.z != 0) {
		float3 g = burnGradient.SampleLevel(linearSampler, uv, 0).xyz;
		float3 n = normalize((skin.rgb * 2 - 1).xzy - g * k);
		return float4(n.xzy * 0.5 + 0.5, skin.a);
	}
	float3 t = skin.rgb * 2 - 1;
	float3 n = normalize(float3(t.xy - s.xy * k, t.z));
	return float4(n * 0.5 + 0.5, skin.a);
}

)";

		struct Constants
		{
			float params[4];
			float gridLo[4];
			std::int32_t gridSize[4];
			float blur[4];
			std::int32_t sunMode[4];
			float soft[4];
			std::int32_t jump[4];
			float feather[4];
			float noise[4];
			float burn[4];
			float burn2[4];
			float suns[21][4];
			float patch[4];
		};

		// Suns over the upper sky only: low ones all round, then higher, then overhead, a higher sun counting for more
		void Suns(Constants& a_out)
		{
			std::uint32_t i = 0;
			float total = 0.f;
			for (const auto [elevation, count] : { std::pair{ 35.f, 8 }, std::pair{ 55.f, 8 }, std::pair{ 75.f, 4 }, std::pair{ 90.f, 1 } }) {
				const float e = XMConvertToRadians(elevation);
				for (int k = 0; k < count; ++k, ++i) {
					const float a = XM_2PI * (static_cast<float>(k) + 0.5f * (elevation == 55.f)) / static_cast<float>(count);
					a_out.suns[i][0] = std::cos(e) * std::cos(a);
					a_out.suns[i][1] = std::cos(e) * std::sin(a);
					a_out.suns[i][2] = std::sin(e);
					a_out.suns[i][3] = std::sin(e) / static_cast<float>(count);
					total += a_out.suns[i][3];
				}
			}
			for (auto& sun : a_out.suns) {
				sun[3] /= total;
			}
		}

		struct Node
		{
			float lo[3];
			std::int32_t first;
			float hi[3];
			std::int32_t count;
		};
		static_assert(sizeof(Node) == 32);

		struct Tri
		{
			float a[4], b[4], c[4], uvab[4], uvc[4];
		};
		static_assert(sizeof(Tri) == 80);

		struct Pipeline
		{
			bool bReady = false;
			std::uint32_t size = 0;  // the side the targets below were made at
			ComPtr<ID3D11VertexShader> vsExposure, vsFull;
			ComPtr<ID3D11PixelShader> psExposure, psSmooth, psResolve, psCompose, psCombine, psSkinTan, psSkinBurn, psSkin, psBurn;
			ComPtr<ID3D11ComputeShader> csSplat, csUnpack, csBlur, csSeedInit, csJump, csTexInit, csTexJump, csEncode, csEncodeBC3, csEncodeBC7;
			ComPtr<ID3D11InputLayout> layout;
			ComPtr<ID3D11Buffer> constants;
			ComPtr<ID3D11SamplerState> linearSampler;
			ComPtr<ID3D11RasterizerState> noCull;
			ComPtr<ID3D11BlendState> max, addAlpha, colourOnly;  // max: the exposure only, the point of the body is written as is
			ComPtr<ID3D11DepthStencilState> depthOff;
			ComPtr<ID3D11RenderTargetView> accumRTV;
			ComPtr<ID3D11ShaderResourceView> accumSRV;
			ComPtr<ID3D11RenderTargetView> positionsRTV, smoothRTV;
			ComPtr<ID3D11ShaderResourceView> positionsSRV, smoothSRV;
			ComPtr<ID3D11RenderTargetView> resolvedRTV;  // the mask before it is packed, R8
			ComPtr<ID3D11ShaderResourceView> resolvedSRV;
			ComPtr<ID3D11Texture2D> blocks;  // the mask's BC4 blocks, a texel each, copied into the mask
			ComPtr<ID3D11UnorderedAccessView> blocksUAV;
		};
		Pipeline g_pipeline;

		std::string Shaders()
		{
			std::string source = kShadersHead;
			for (std::uint32_t i = 0; i < kTextures; ++i) {
				source += std::format("\tcase {}: return alphas[{}].SampleLevel(linearSampler, a_uv, 0).a;\n", i, i);
			}
			return source + kShadersTail;
		}

		// Compiled shaders kept between launches, by entry and target, for the source they were compiled from
		constexpr const char* kShaderCache = "Data/SKSE/Plugins/DynamicSunExposure/shaders.bin";
		std::unordered_map<std::string, std::vector<char>> g_cached;
		bool g_bCacheChanged = false;

		std::uint64_t HashOf(std::string_view a_text)
		{
			std::uint64_t hash = 14695981039346656037ull;
			for (const unsigned char c : a_text) {
				hash = (hash ^ c) * 1099511628211ull;
			}
			return hash;
		}

		// The cache's shaders when it was written for this source; one for another source is compiled over
		void LoadShaderCache(std::uint64_t a_hash)
		{
			std::ifstream in(kShaderCache, std::ios::binary);
			std::uint64_t hash = 0;
			std::uint32_t count = 0;
			if (!in || !in.read(reinterpret_cast<char*>(&hash), sizeof(hash)) || hash != a_hash) {
				return;
			}
			const auto malformed = [] {
				spdlog::warn("bake: the shader cache {} is malformed; the shaders are compiled again", kShaderCache);
				g_cached.clear();
			};
			if (!in.read(reinterpret_cast<char*>(&count), sizeof(count))) {
				return malformed();
			}
			for (std::uint32_t i = 0; i < count; ++i) {
				std::uint32_t keySize = 0;
				std::uint32_t codeSize = 0;
				if (!in.read(reinterpret_cast<char*>(&keySize), sizeof(keySize)) || keySize > 256) {
					return malformed();
				}
				std::string key(keySize, '\0');
				if (!in.read(key.data(), keySize) || !in.read(reinterpret_cast<char*>(&codeSize), sizeof(codeSize)) || codeSize > (1u << 24)) {
					return malformed();
				}
				std::vector<char> code(codeSize);
				if (!in.read(code.data(), codeSize)) {
					return malformed();
				}
				g_cached[std::move(key)] = std::move(code);
			}
		}

		void SaveShaderCache(std::uint64_t a_hash)
		{
			std::error_code error;
			std::filesystem::create_directories(std::filesystem::path(kShaderCache).parent_path(), error);
			std::ofstream out(kShaderCache, std::ios::binary | std::ios::trunc);
			const auto count = static_cast<std::uint32_t>(g_cached.size());
			out.write(reinterpret_cast<const char*>(&a_hash), sizeof(a_hash));
			out.write(reinterpret_cast<const char*>(&count), sizeof(count));
			for (const auto& [key, code] : g_cached) {
				const auto keySize = static_cast<std::uint32_t>(key.size());
				const auto codeSize = static_cast<std::uint32_t>(code.size());
				out.write(reinterpret_cast<const char*>(&keySize), sizeof(keySize));
				out.write(key.data(), keySize);
				out.write(reinterpret_cast<const char*>(&codeSize), sizeof(codeSize));
				out.write(code.data(), codeSize);
			}
			if (!out) {
				spdlog::warn("bake: the shader cache {} could not be written; the shaders are compiled again next launch", kShaderCache);
			}
		}

		ComPtr<ID3DBlob> Compile(const char* a_entry, const char* a_target, std::string& a_error)
		{
			static const std::string source = Shaders();
			const auto key = std::format("{}|{}", a_entry, a_target);
			ComPtr<ID3DBlob> code, errors;
			if (const auto cached = g_cached.find(key); cached != g_cached.end() && SUCCEEDED(D3DCreateBlob(cached->second.size(), &code))) {
				std::memcpy(code->GetBufferPointer(), cached->second.data(), cached->second.size());
				return code;
			}
			if (FAILED(D3DCompile(source.data(), source.size(), "DynamicSunExposure", nullptr, nullptr, a_entry, a_target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
				a_error = std::format("shader {} did not compile: {}", a_entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
				return nullptr;
			}
			const auto* bytes = static_cast<const char*>(code->GetBufferPointer());
			g_cached[key].assign(bytes, bytes + code->GetBufferSize());
			g_bCacheChanged = true;
			return code;
		}

		bool Setup(ID3D11Device* a_device, std::string& a_error)
		{
			auto& p = g_pipeline;
			const auto vs = [&](const char* a_entry, ComPtr<ID3D11VertexShader>& a_out) {
				auto code = Compile(a_entry, "vs_5_0", a_error);
				return code && SUCCEEDED(a_device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &a_out)) ? code : nullptr;
			};
			const auto ps = [&](const char* a_entry, ComPtr<ID3D11PixelShader>& a_out) {
				auto code = Compile(a_entry, "ps_5_0", a_error);
				return code && SUCCEEDED(a_device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &a_out));
			};
			const auto cs = [&](const char* a_entry, ComPtr<ID3D11ComputeShader>& a_out) {
				auto code = Compile(a_entry, "cs_5_0", a_error);
				return code && SUCCEEDED(a_device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &a_out));
			};
			auto exposureCode = vs("VSExposure", p.vsExposure);
			if (!exposureCode || !vs("VSFull", p.vsFull) || !ps("PSExposure", p.psExposure) || !ps("PSSmooth", p.psSmooth) || !ps("PSResolve", p.psResolve) ||
				!ps("PSCompose", p.psCompose) || !ps("PSCombine", p.psCombine) || !ps("PSSkinTan", p.psSkinTan) || !ps("PSSkinBurn", p.psSkinBurn) || !ps("PSSkin", p.psSkin) || !ps("PSBurn", p.psBurn) || !cs("CSSplat", p.csSplat) || !cs("CSUnpack", p.csUnpack) || !cs("CSBlur", p.csBlur) ||
				!cs("CSSeedInit", p.csSeedInit) || !cs("CSJump", p.csJump) || !cs("CSTexInit", p.csTexInit) || !cs("CSTexJump", p.csTexJump) || !cs("CSEncode", p.csEncode) || !cs("CSEncodeBC3", p.csEncodeBC3) || !cs("CSEncodeBC7", p.csEncodeBC7)) {
				if (a_error.empty()) {
					a_error = "a shader could not be created";
				}
				return false;
			}
			const D3D11_INPUT_ELEMENT_DESC elements[] = {
				{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(mesh::Vertex, px), D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(mesh::Vertex, u), D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(mesh::Vertex, nx), D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};
			bool ok = SUCCEEDED(a_device->CreateInputLayout(elements, 3, exposureCode->GetBufferPointer(), exposureCode->GetBufferSize(), &p.layout));

			D3D11_BUFFER_DESC constants{ sizeof(Constants), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
			ok = ok && SUCCEEDED(a_device->CreateBuffer(&constants, nullptr, &p.constants));

			D3D11_SAMPLER_DESC sampler{};
			sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			sampler.MaxLOD = D3D11_FLOAT32_MAX;
			ok = ok && SUCCEEDED(a_device->CreateSamplerState(&sampler, &p.linearSampler));

			D3D11_RASTERIZER_DESC raster{};
			raster.FillMode = D3D11_FILL_SOLID;
			raster.CullMode = D3D11_CULL_NONE;
			raster.DepthClipEnable = TRUE;
			ok = ok && SUCCEEDED(a_device->CreateRasterizerState(&raster, &p.noCull));

			// Skin shapes over the same texels keep the most exposed; one is not stacked on another
			D3D11_BLEND_DESC blend{};
			blend.IndependentBlendEnable = TRUE;
			blend.RenderTarget[0].BlendEnable = TRUE;
			blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
			blend.RenderTarget[0].SrcBlendAlpha = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
			blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
			blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			blend.RenderTarget[1].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			ok = ok && SUCCEEDED(a_device->CreateBlendState(&blend, &p.max));
			blend.IndependentBlendEnable = FALSE;
			blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
			blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
			ok = ok && SUCCEEDED(a_device->CreateBlendState(&blend, &p.addAlpha));
			D3D11_BLEND_DESC colour{};
			colour.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			ok = ok && SUCCEEDED(a_device->CreateBlendState(&colour, &p.colourOnly));

			D3D11_DEPTH_STENCIL_DESC depth{};
			depth.DepthEnable = FALSE;
			ok = ok && SUCCEEDED(a_device->CreateDepthStencilState(&depth, &p.depthOff));

			if (!ok) {
				a_error = "the bake's states could not be created";
				return false;
			}
			p.bReady = true;
			return true;
		}

		// The bake's own targets, made again when the masks' side changes
		bool Targets(ID3D11Device* a_device, std::uint32_t a_size, std::string& a_error)
		{
			auto& p = g_pipeline;
			bool ok = true;
			ComPtr<ID3D11Texture2D> accumTexture;
			const D3D11_TEXTURE2D_DESC texture{ a_size, a_size, 1, 1, DXGI_FORMAT_R16G16_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			ok = ok && SUCCEEDED(a_device->CreateTexture2D(&texture, nullptr, &accumTexture));
			ok = ok && SUCCEEDED(a_device->CreateRenderTargetView(accumTexture.Get(), nullptr, &p.accumRTV));
			ok = ok && SUCCEEDED(a_device->CreateShaderResourceView(accumTexture.Get(), nullptr, &p.accumSRV));
			ComPtr<ID3D11Texture2D> smoothTexture, positionsTexture;
			ok = ok && SUCCEEDED(a_device->CreateTexture2D(&texture, nullptr, &smoothTexture));
			ok = ok && SUCCEEDED(a_device->CreateRenderTargetView(smoothTexture.Get(), nullptr, &p.smoothRTV));
			ok = ok && SUCCEEDED(a_device->CreateShaderResourceView(smoothTexture.Get(), nullptr, &p.smoothSRV));
			auto positions = texture;
			positions.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
			ok = ok && SUCCEEDED(a_device->CreateTexture2D(&positions, nullptr, &positionsTexture));
			ok = ok && SUCCEEDED(a_device->CreateRenderTargetView(positionsTexture.Get(), nullptr, &p.positionsRTV));
			ok = ok && SUCCEEDED(a_device->CreateShaderResourceView(positionsTexture.Get(), nullptr, &p.positionsSRV));
			ComPtr<ID3D11Texture2D> resolvedTexture;
			auto resolved = texture;
			resolved.Format = DXGI_FORMAT_R8_UNORM;
			ok = ok && SUCCEEDED(a_device->CreateTexture2D(&resolved, nullptr, &resolvedTexture));
			ok = ok && SUCCEEDED(a_device->CreateRenderTargetView(resolvedTexture.Get(), nullptr, &p.resolvedRTV));
			ok = ok && SUCCEEDED(a_device->CreateShaderResourceView(resolvedTexture.Get(), nullptr, &p.resolvedSRV));
			const D3D11_TEXTURE2D_DESC blocks{ a_size / 4, a_size / 4, 1, 1, DXGI_FORMAT_R32G32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			ok = ok && SUCCEEDED(a_device->CreateTexture2D(&blocks, nullptr, &p.blocks));
			ok = ok && SUCCEEDED(a_device->CreateUnorderedAccessView(p.blocks.Get(), nullptr, &p.blocksUAV));
			if (!ok) {
				a_error = std::format("the bake's {0}x{0} targets could not be created", a_size);
				return false;
			}
			p.size = a_size;
			return true;
		}

		std::uint32_t SizeOf(ID3D11RenderTargetView* a_target)
		{
			ComPtr<ID3D11Resource> resource;
			a_target->GetResource(&resource);
			ComPtr<ID3D11Texture2D> texture;
			D3D11_TEXTURE2D_DESC desc{};
			if (resource && SUCCEEDED(resource.As(&texture))) {
				texture->GetDesc(&desc);
			}
			return desc.Width;
		}

		struct Buffers
		{
			ComPtr<ID3D11Buffer> vertices, indices;
			UINT count = 0;
		};

		bool Upload(ID3D11Device* a_device, const mesh::Mesh& a_mesh, Buffers& a_out)
		{
			D3D11_BUFFER_DESC desc{ static_cast<UINT>(a_mesh.vertices.size() * sizeof(mesh::Vertex)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
			D3D11_SUBRESOURCE_DATA data{ a_mesh.vertices.data() };
			if (FAILED(a_device->CreateBuffer(&desc, &data, &a_out.vertices))) {
				return false;
			}
			desc = { static_cast<UINT>(a_mesh.indices.size() * sizeof(std::uint32_t)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0 };
			data = { a_mesh.indices.data() };
			if (FAILED(a_device->CreateBuffer(&desc, &data, &a_out.indices))) {
				return false;
			}
			a_out.count = static_cast<UINT>(a_mesh.indices.size());
			return true;
		}

		template <class T>
		ComPtr<ID3D11ShaderResourceView> Structured(ID3D11Device* a_device, const std::vector<T>& a_items)
		{
			ComPtr<ID3D11Buffer> buffer;
			ComPtr<ID3D11ShaderResourceView> view;
			const D3D11_BUFFER_DESC desc{ static_cast<UINT>(a_items.size() * sizeof(T)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(T) };
			const D3D11_SUBRESOURCE_DATA data{ a_items.data() };
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{ DXGI_FORMAT_UNKNOWN, D3D11_SRV_DIMENSION_BUFFER };
			srv.Buffer.NumElements = static_cast<UINT>(a_items.size());
			if (FAILED(a_device->CreateBuffer(&desc, &data, &buffer)) || FAILED(a_device->CreateShaderResourceView(buffer.Get(), &srv, &view))) {
				return nullptr;
			}
			return view;
		}

		void SetConstants(ID3D11DeviceContext* a_context, const Constants& a_constants)
		{
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (SUCCEEDED(a_context->Map(g_pipeline.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
				std::memcpy(mapped.pData, &a_constants, sizeof(Constants));
				a_context->Unmap(g_pipeline.constants.Get(), 0);
			}
		}

		// The armor's triangles in a bounding volume tree: halves split at the middle triangle along the longest side, up to
		// four triangles a leaf
		void Build(std::vector<Tri>& a_tris, std::vector<Node>& a_nodes)
		{
			std::vector<std::uint32_t> order(a_tris.size());
			std::iota(order.begin(), order.end(), 0u);
			const auto centre = [&](std::uint32_t a_tri, int a_axis) { return a_tris[a_tri].a[a_axis] + a_tris[a_tri].b[a_axis] + a_tris[a_tri].c[a_axis]; };
			struct Range
			{
				std::uint32_t node, first, count;
			};
			a_nodes.assign(1, Node{});
			std::vector<Range> pending{ { 0, 0, static_cast<std::uint32_t>(a_tris.size()) } };
			while (!pending.empty()) {
				const auto range = pending.back();
				pending.pop_back();
				Node node{ { FLT_MAX, FLT_MAX, FLT_MAX }, 0, { -FLT_MAX, -FLT_MAX, -FLT_MAX }, 0 };
				for (std::uint32_t i = range.first; i < range.first + range.count; ++i) {
					const auto& t = a_tris[order[i]];
					for (int axis = 0; axis < 3; ++axis) {
						node.lo[axis] = (std::min)({ node.lo[axis], t.a[axis], t.b[axis], t.c[axis] });
						node.hi[axis] = (std::max)({ node.hi[axis], t.a[axis], t.b[axis], t.c[axis] });
					}
				}
				if (range.count <= 4) {
					node.first = static_cast<std::int32_t>(range.first);
					node.count = static_cast<std::int32_t>(range.count);
				} else {
					int axis = 0;
					for (int k = 1; k < 3; ++k) {
						if (node.hi[k] - node.lo[k] > node.hi[axis] - node.lo[axis]) {
							axis = k;
						}
					}
					const auto half = range.count / 2;
					std::nth_element(order.begin() + range.first, order.begin() + range.first + half, order.begin() + range.first + range.count,
						[&](std::uint32_t a, std::uint32_t b) { return centre(a, axis) < centre(b, axis); });
					node.first = static_cast<std::int32_t>(a_nodes.size());
					node.count = -1;
					a_nodes.resize(a_nodes.size() + 2);
					pending.push_back({ static_cast<std::uint32_t>(node.first), range.first, half });
					pending.push_back({ static_cast<std::uint32_t>(node.first) + 1, range.first + half, range.count - half });
				}
				a_nodes[range.node] = node;
			}
			std::vector<Tri> sorted;
			sorted.reserve(a_tris.size());
			for (const auto i : order) {
				sorted.push_back(a_tris[i]);
			}
			a_tris = std::move(sorted);
		}

		// The shaders compiled once, on a thread of their own: some seconds that must not stall a frame
		constexpr int kSetupNone = 0, kSetupRunning = 1, kSetupReady = 2, kSetupFailed = 3;
		std::atomic<int> g_setup{ kSetupNone };
	}

	bool Ready()
	{
		if (const auto state = g_setup.load(); state != kSetupNone) {
			return state == kSetupReady;
		}
		auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
		auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
		if (int expected = kSetupNone; !device || !g_setup.compare_exchange_strong(expected, kSetupRunning)) {
			return false;
		}
		// On the calling thread: the game waits at data loaded until the shaders are ready
		const auto started = std::chrono::steady_clock::now();
		const auto hash = HashOf(Shaders());
		LoadShaderCache(hash);
		const auto cached = g_cached.size();
		std::string error;
		const bool bReady = Setup(device, error);
		if (bReady) {
			spdlog::info("bake: shaders ready in {:.0f} ms, {} from the cache", std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count(), cached);
			if (g_bCacheChanged) {
				SaveShaderCache(hash);
			}
		} else {
			spdlog::error("bake: {}", error);
		}
		g_cached.clear();
		g_setup = bReady ? kSetupReady : kSetupFailed;
		return bReady;
	}

	namespace
	{
		ID3D11Device* Device(ID3D11DeviceContext** a_immediate, std::string& a_error)
		{
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
			*a_immediate = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
			if (!device || !*a_immediate) {
				a_error = "no renderer yet";
				return nullptr;
			}
			if (!Ready()) {
				a_error = g_setup.load() == kSetupFailed ? "the bake's shaders did not compile; the log says why" : "the bake's shaders are still compiling";
				return nullptr;
			}
			return device;
		}

		void BurnConstants(Constants& a_out)
		{
			a_out.burn[0] = (std::max)(g_crackSize, 0.05f);
			a_out.burn[1] = (std::max)(g_crackWidth, 0.001f);
			a_out.burn[2] = g_crackDepth;
			a_out.burn[3] = (std::max)(g_blisterSize, 0.02f);
			a_out.burn2[0] = g_blisterDensity;
			a_out.burn2[1] = g_burnStrength;
		}

		// What a tan or burn is drawn into before it is packed, one per side, shared by every actor's
		struct Packer
		{
			std::uint32_t side = 0;
			ComPtr<ID3D11RenderTargetView> target;
			ComPtr<ID3D11ShaderResourceView> view;
			ComPtr<ID3D11Texture2D> blocks;
			ComPtr<ID3D11UnorderedAccessView> blocksUAV;
		};
		std::vector<Packer> g_packers;

		// The game's context state, saved before a bake draws on the immediate context and put back after; a wrapper such as
		// ENB hands out an unwrapped deferred context its own objects crash on, so nothing is recorded apart
		class ContextGuard
		{
		public:
			static constexpr UINT kViews = 48;  // every SRV slot the shaders read, t0 to t44
			static constexpr UINT kUAVs = D3D11_PS_CS_UAV_REGISTER_COUNT;

			explicit ContextGuard(ID3D11DeviceContext* a_context) :
				_context(a_context)
			{
				auto* c = _context;
				c->IAGetInputLayout(&_layout);
				c->IAGetPrimitiveTopology(&_topology);
				c->IAGetVertexBuffers(0, 1, &_vertices, &_stride, &_offset);
				c->IAGetIndexBuffer(&_indices, &_indexFormat, &_indexOffset);
				c->VSGetShader(&_vs, nullptr, nullptr);
				c->VSGetConstantBuffers(0, 1, &_vsConstants);
				c->HSGetShader(&_hs, nullptr, nullptr);
				c->DSGetShader(&_ds, nullptr, nullptr);
				c->GSGetShader(&_gs, nullptr, nullptr);
				c->PSGetShader(&_ps, nullptr, nullptr);
				c->PSGetConstantBuffers(0, 1, &_psConstants);
				c->PSGetSamplers(0, 1, &_psSampler);
				c->PSGetShaderResources(0, kViews, _psViews);
				c->CSGetShader(&_cs, nullptr, nullptr);
				c->CSGetConstantBuffers(0, 1, &_csConstants);
				c->CSGetShaderResources(0, kViews, _csViews);
				c->CSGetUnorderedAccessViews(0, kUAVs, _csUAVs);
				c->RSGetState(&_raster);
				_viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
				c->RSGetViewports(&_viewportCount, _viewports);
				c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, _targets, &_depth);
				c->OMGetBlendState(&_blend, _blendFactor, &_sampleMask);
				c->OMGetDepthStencilState(&_depthState, &_stencilRef);
				c->GetPredication(&_predicate, &_predicateValue);
				// The stages a bake does not set, cleared as a fresh context has them
				c->HSSetShader(nullptr, nullptr, 0);
				c->DSSetShader(nullptr, nullptr, 0);
				c->GSSetShader(nullptr, nullptr, 0);
				c->SetPredication(nullptr, FALSE);
			}

			~ContextGuard()
			{
				auto* c = _context;
				c->IASetInputLayout(_layout);
				c->IASetPrimitiveTopology(_topology);
				c->IASetVertexBuffers(0, 1, &_vertices, &_stride, &_offset);
				c->IASetIndexBuffer(_indices, _indexFormat, _indexOffset);
				c->VSSetShader(_vs, nullptr, 0);
				c->VSSetConstantBuffers(0, 1, &_vsConstants);
				c->HSSetShader(_hs, nullptr, 0);
				c->DSSetShader(_ds, nullptr, 0);
				c->GSSetShader(_gs, nullptr, 0);
				c->PSSetShader(_ps, nullptr, 0);
				c->PSSetConstantBuffers(0, 1, &_psConstants);
				c->PSSetSamplers(0, 1, &_psSampler);
				c->PSSetShaderResources(0, kViews, _psViews);
				c->CSSetShader(_cs, nullptr, 0);
				c->CSSetConstantBuffers(0, 1, &_csConstants);
				c->CSSetShaderResources(0, kViews, _csViews);
				c->CSSetUnorderedAccessViews(0, kUAVs, _csUAVs, nullptr);
				c->RSSetState(_raster);
				c->RSSetViewports(_viewportCount, _viewports);
				c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, _targets, _depth);
				c->OMSetBlendState(_blend, _blendFactor, _sampleMask);
				c->OMSetDepthStencilState(_depthState, _stencilRef);
				c->SetPredication(_predicate, _predicateValue);
				// The Get calls added a reference to each
				const auto release = [](auto* a_object) {
					if (a_object) {
						a_object->Release();
					}
				};
				for (auto* one : std::initializer_list<IUnknown*>{ _layout, _vertices, _indices, _vs, _vsConstants, _hs, _ds, _gs, _ps, _psConstants, _psSampler, _cs, _csConstants,
						 _raster, _depth, _blend, _depthState, _predicate }) {
					release(one);
				}
				std::ranges::for_each(_psViews, release);
				std::ranges::for_each(_csViews, release);
				std::ranges::for_each(_csUAVs, release);
				std::ranges::for_each(_targets, release);
			}

			ContextGuard(const ContextGuard&) = delete;
			ContextGuard& operator=(const ContextGuard&) = delete;

		private:
			ID3D11DeviceContext* _context;
			ID3D11InputLayout* _layout = nullptr;
			D3D11_PRIMITIVE_TOPOLOGY _topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
			ID3D11Buffer* _vertices = nullptr;
			UINT _stride = 0;
			UINT _offset = 0;
			ID3D11Buffer* _indices = nullptr;
			DXGI_FORMAT _indexFormat = DXGI_FORMAT_UNKNOWN;
			UINT _indexOffset = 0;
			ID3D11VertexShader* _vs = nullptr;
			ID3D11Buffer* _vsConstants = nullptr;
			ID3D11HullShader* _hs = nullptr;
			ID3D11DomainShader* _ds = nullptr;
			ID3D11GeometryShader* _gs = nullptr;
			ID3D11PixelShader* _ps = nullptr;
			ID3D11Buffer* _psConstants = nullptr;
			ID3D11SamplerState* _psSampler = nullptr;
			ID3D11ShaderResourceView* _psViews[kViews]{};
			ID3D11ComputeShader* _cs = nullptr;
			ID3D11Buffer* _csConstants = nullptr;
			ID3D11ShaderResourceView* _csViews[kViews]{};
			ID3D11UnorderedAccessView* _csUAVs[kUAVs]{};
			ID3D11RasterizerState* _raster = nullptr;
			UINT _viewportCount = 0;
			D3D11_VIEWPORT _viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			ID3D11RenderTargetView* _targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			ID3D11DepthStencilView* _depth = nullptr;
			ID3D11BlendState* _blend = nullptr;
			FLOAT _blendFactor[4]{};
			UINT _sampleMask = 0xFFFFFFFF;
			ID3D11DepthStencilState* _depthState = nullptr;
			UINT _stencilRef = 0;
			ID3D11Predicate* _predicate = nullptr;
			BOOL _predicateValue = FALSE;
		};

		// After a bake: the packers past 2048 hold hundreds of megabytes; made again when next needed
		bool Done()
		{
			std::erase_if(g_packers, [](const Packer& a_packer) { return a_packer.side > 2048; });
			return true;
		}


		Packer* PackerFor(ID3D11Device* a_device, std::uint32_t a_side, std::string& a_error)
		{
			if (const auto it = std::ranges::find(g_packers, a_side, &Packer::side); it != g_packers.end()) {
				return &*it;
			}
			Packer packer{ a_side };
			ComPtr<ID3D11Texture2D> texture;
			// Every mip, made from the first once it is drawn
			const D3D11_TEXTURE2D_DESC desc{ a_side, a_side, 0, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS };
			const D3D11_TEXTURE2D_DESC blocks{ a_side / 4, a_side / 4, 1, 1, DXGI_FORMAT_R32G32B32A32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			if (FAILED(a_device->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(a_device->CreateRenderTargetView(texture.Get(), nullptr, &packer.target)) ||
				FAILED(a_device->CreateShaderResourceView(texture.Get(), nullptr, &packer.view)) || FAILED(a_device->CreateTexture2D(&blocks, nullptr, &packer.blocks)) ||
				FAILED(a_device->CreateUnorderedAccessView(packer.blocks.Get(), nullptr, &packer.blocksUAV))) {
				a_error = std::format("the {0}x{0} packing targets could not be created", a_side);
				return nullptr;
			}
			return &g_packers.emplace_back(std::move(packer));
		}

		// What was drawn into the packer, its mips made from it, each as BC7 blocks copied into the same mip of a_target
		void Pack(ID3D11DeviceContext* a_context, const Packer& a_packer, ID3D11Texture2D* a_target)
		{
			D3D11_TEXTURE2D_DESC desc{};
			a_target->GetDesc(&desc);
			auto& p = g_pipeline;
			a_context->OMSetRenderTargets(0, nullptr, nullptr);
			if (desc.MipLevels > 1) {
				a_context->GenerateMips(a_packer.view.Get());
			}
			ID3D11Buffer* constants = p.constants.Get();
			ID3D11ShaderResourceView* view = a_packer.view.Get();
			ID3D11UnorderedAccessView* blocks = a_packer.blocksUAV.Get();
			ID3D11ShaderResourceView* noView = nullptr;
			ID3D11UnorderedAccessView* noBlocks = nullptr;
			for (UINT mip = 0; mip < desc.MipLevels; ++mip) {
				const auto side = (std::max)(a_packer.side >> mip, 1u);
				const auto blocksSide = (side + 3) / 4;
				Constants c{};
				c.jump[1] = static_cast<std::int32_t>(side);
				c.jump[2] = static_cast<std::int32_t>(mip);
				SetConstants(a_context, c);
				a_context->CSSetConstantBuffers(0, 1, &constants);
				a_context->CSSetShaderResources(0, 1, &view);
				a_context->CSSetUnorderedAccessViews(7, 1, &blocks, nullptr);
				a_context->CSSetShader(p.csEncodeBC7.Get(), nullptr, 0);
				a_context->Dispatch((blocksSide + 7) / 8, (blocksSide + 7) / 8, 1);
				a_context->CSSetUnorderedAccessViews(7, 1, &noBlocks, nullptr);
				a_context->CSSetShaderResources(0, 1, &noView);
				const D3D11_BOX box{ 0, 0, 0, blocksSide, blocksSide, 1 };
				a_context->CopySubresourceRegion(a_target, mip, 0, 0, 0, a_packer.blocks.Get(), 0, &box);
			}
			a_context->CSSetShader(nullptr, nullptr, 0);
		}

		std::uint32_t SideOf(ID3D11Texture2D* a_texture)
		{
			D3D11_TEXTURE2D_DESC desc{};
			a_texture->GetDesc(&desc);
			return desc.Width;
		}
	}

	float& Softness()
	{
		return g_softness;
	}

	float& Reach()
	{
		return g_reach;
	}

	std::uint32_t& Rays()
	{
		return g_rays;
	}

	std::uint32_t& SunMode()
	{
		return g_sunMode;
	}

	std::uint32_t& Softening()
	{
		return g_softening;
	}

	bool& Jitter()
	{
		return g_bJitter;
	}

	float& Spread()
	{
		return g_spread;
	}

	std::uint32_t& FadeCurve()
	{
		return g_fadeCurve;
	}

	bool& FeatherByCloth()
	{
		return g_bFeatherByCloth;
	}

	float& MinWidth()
	{
		return g_minWidth;
	}

	bool& FeatherByLine()
	{
		return g_bFeatherByLine;
	}

	float& NoiseStrength()
	{
		return g_noiseStrength;
	}

	float& NoiseSize()
	{
		return g_noiseSize;
	}

	bool& FadeByReach()
	{
		return g_bFadeByReach;
	}

	float& MinAlpha()
	{
		return g_minAlpha;
	}

	float& Wobble()
	{
		return g_wobble;
	}

	float& WobbleSize()
	{
		return g_wobbleSize;
	}

	float& PatchStrength()
	{
		return g_patchStrength;
	}

	float& PatchSize()
	{
		return g_patchSize;
	}

	std::uint32_t& Size()
	{
		return g_size;
	}

	std::uint32_t& SmallSize()
	{
		return g_smallSize;
	}

	std::uint32_t& HeadSize()
	{
		return g_headSize;
	}

	bool Compose(const std::vector<std::pair<std::vector<ID3D11ShaderResourceView*>, float>>& a_outfits, ID3D11ShaderResourceView* a_skin, ID3D11Texture2D* a_tan, std::string& a_error)
	{
		for (const auto& [masks, weight] : a_outfits) {
			if (masks.empty() || masks.size() > kTextures) {
				a_error = std::format("an outfit of {} masks; 1 to {} compose", masks.size(), kTextures);
				return false;
			}
		}
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		ContextGuard guard(immediate);
		auto* context = immediate;
		auto& p = g_pipeline;
		auto* packer = PackerFor(device, SideOf(a_tan), a_error);
		if (!packer) {
			return false;
		}
		ID3D11RenderTargetView* a_target = packer->target.Get();
		const float untanned[4]{ 65.f / 255.f, 65.f / 255.f, 65.f / 255.f, 0.f };  // the shaders' kGrey: compose writes alpha only, so the colour is this
		context->ClearRenderTargetView(a_target, untanned);
		const auto side = static_cast<float>(packer->side);
		const D3D11_VIEWPORT maskView{ 0, 0, side, side, 0, 1 };
		context->OMSetRenderTargets(1, &a_target, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->OMSetBlendState(p.addAlpha.Get(), nullptr, 0xFFFFFFFF);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &maskView);
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(p.vsFull.Get(), nullptr, 0);
		ID3D11Buffer* constants = p.constants.Get();
		context->PSSetConstantBuffers(0, 1, &constants);
		// The skin's own colour under the tan, so the overlay tinted is the skin tinted
		if (a_skin) {
			Constants c{};
			c.jump[1] = static_cast<std::int32_t>(side);
			SetConstants(context, c);
			ID3D11SamplerState* sampler = p.linearSampler.Get();
			context->PSSetSamplers(0, 1, &sampler);
			context->OMSetBlendState(p.colourOnly.Get(), nullptr, 0xFFFFFFFF);
			context->PSSetShader(p.psSkin.Get(), nullptr, 0);
			context->PSSetShaderResources(0, 1, &a_skin);
			context->Draw(3, 0);
			context->OMSetBlendState(p.addAlpha.Get(), nullptr, 0xFFFFFFFF);
		}
		context->PSSetShader(p.psCompose.Get(), nullptr, 0);
		ID3D11ShaderResourceView* none[kTextures]{};
		for (const auto& [masks, weight] : a_outfits) {
			Constants c{};
			c.params[0] = weight;
			c.jump[0] = static_cast<std::int32_t>(masks.size());
			SetConstants(context, c);
			context->PSSetShaderResources(4, static_cast<UINT>(masks.size()), masks.data());
			context->Draw(3, 0);
			context->PSSetShaderResources(4, kTextures, none);
		}
		context->PSSetShaderResources(0, 1, none);
		Pack(context, *packer, a_tan);
		return Done();
	}

	bool SkinTan(ID3D11ShaderResourceView* a_under, ID3D11ShaderResourceView* a_tan, const float* a_tint, const float* a_tone, ID3D11Texture2D* a_out, std::string& a_error)
	{
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		ContextGuard guard(immediate);
		auto* context = immediate;
		auto& p = g_pipeline;
		const auto side = SideOf(a_out);
		auto* packer = PackerFor(device, side, a_error);
		if (!packer) {
			return false;
		}
		Constants c{};
		c.params[0] = a_tint[0];
		c.params[1] = a_tint[1];
		c.params[2] = a_tint[2];
		c.gridLo[0] = a_tone[0];  // no grid in this pass: the actor's tone
		c.gridLo[1] = a_tone[1];
		c.gridLo[2] = a_tone[2];
		c.jump[1] = static_cast<std::int32_t>(side);
		SetConstants(context, c);
		ID3D11Buffer* constants = p.constants.Get();
		context->PSSetConstantBuffers(0, 1, &constants);
		ID3D11SamplerState* sampler = p.linearSampler.Get();
		context->PSSetSamplers(0, 1, &sampler);
		const D3D11_VIEWPORT view{ 0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1 };
		ID3D11RenderTargetView* target = packer->target.Get();
		context->OMSetRenderTargets(1, &target, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &view);
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(p.vsFull.Get(), nullptr, 0);
		context->PSSetShader(p.psSkinTan.Get(), nullptr, 0);
		context->PSSetShaderResources(0, 1, &a_under);
		context->PSSetShaderResources(4, 1, &a_tan);
		context->Draw(3, 0);
		ID3D11ShaderResourceView* none = nullptr;
		context->PSSetShaderResources(0, 1, &none);
		context->PSSetShaderResources(4, 1, &none);
		Pack(context, *packer, a_out);
		return Done();
	}

	bool Combine(const std::vector<ID3D11ShaderResourceView*>& a_masks, ID3D11Texture2D* a_mask, std::string& a_error)
	{
		if (a_masks.empty() || a_masks.size() > kTextures) {
			a_error = std::format("an outfit of {} masks; 1 to {} combine", a_masks.size(), kTextures);
			return false;
		}
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		ContextGuard guard(immediate);
		auto* context = immediate;
		auto& p = g_pipeline;
		D3D11_TEXTURE2D_DESC desc{};
		a_mask->GetDesc(&desc);
		const auto side = desc.Width;
		if (p.size != side && !Targets(device, side, a_error)) {
			return false;
		}
		Constants c{};
		c.jump[0] = static_cast<std::int32_t>(a_masks.size());
		c.jump[1] = static_cast<std::int32_t>(side);
		SetConstants(context, c);
		ID3D11Buffer* constants = p.constants.Get();
		context->PSSetConstantBuffers(0, 1, &constants);
		context->CSSetConstantBuffers(0, 1, &constants);
		const D3D11_VIEWPORT view{ 0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1 };
		ID3D11RenderTargetView* resolved = p.resolvedRTV.Get();
		context->OMSetRenderTargets(1, &resolved, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &view);
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(p.vsFull.Get(), nullptr, 0);
		context->PSSetShader(p.psCombine.Get(), nullptr, 0);
		context->PSSetShaderResources(4, static_cast<UINT>(a_masks.size()), a_masks.data());
		context->Draw(3, 0);
		ID3D11ShaderResourceView* none[kTextures]{};
		context->PSSetShaderResources(4, kTextures, none);
		context->OMSetRenderTargets(0, nullptr, nullptr);

		// Packed into BC4 blocks, copied into the outfit's mask
		ID3D11ShaderResourceView* resolvedView = p.resolvedSRV.Get();
		ID3D11UnorderedAccessView* blocks = p.blocksUAV.Get();
		ID3D11UnorderedAccessView* noBlocks = nullptr;
		context->CSSetShaderResources(0, 1, &resolvedView);
		context->CSSetUnorderedAccessViews(7, 1, &blocks, nullptr);
		context->CSSetShader(p.csEncode.Get(), nullptr, 0);
		context->Dispatch((side / 4 + 7) / 8, (side / 4 + 7) / 8, 1);
		context->CSSetUnorderedAccessViews(7, 1, &noBlocks, nullptr);
		context->CSSetShaderResources(0, 1, none);
		context->CSSetShader(nullptr, nullptr, 0);
		context->CopySubresourceRegion(a_mask, 0, 0, 0, 0, p.blocks.Get(), 0, nullptr);
		return Done();
	}

	bool SkinBurn(ID3D11ShaderResourceView* a_under, ID3D11ShaderResourceView* a_tan, ID3D11ShaderResourceView* a_slopes, ID3D11ShaderResourceView* a_gradient, bool a_bModelSpace, ID3D11Texture2D* a_out, std::string& a_error)
	{
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		ContextGuard guard(immediate);
		auto* context = immediate;
		auto& p = g_pipeline;
		const auto side = SideOf(a_out);
		auto* packer = PackerFor(device, side, a_error);
		if (!packer) {
			return false;
		}
		Constants c{};
		BurnConstants(c);
		c.jump[1] = static_cast<std::int32_t>(side);
		c.jump[2] = a_bModelSpace ? 1 : 0;
		SetConstants(context, c);
		ID3D11Buffer* constants = p.constants.Get();
		context->PSSetConstantBuffers(0, 1, &constants);
		ID3D11SamplerState* sampler = p.linearSampler.Get();
		context->PSSetSamplers(0, 1, &sampler);
		const D3D11_VIEWPORT view{ 0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1 };
		ID3D11RenderTargetView* target = packer->target.Get();
		context->OMSetRenderTargets(1, &target, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &view);
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(p.vsFull.Get(), nullptr, 0);
		context->PSSetShader(p.psSkinBurn.Get(), nullptr, 0);
		context->PSSetShaderResources(0, 1, &a_under);
		context->PSSetShaderResources(4, 1, &a_tan);
		ID3D11ShaderResourceView* burns[2]{ a_slopes, a_gradient };
		context->PSSetShaderResources(43, 2, burns);
		context->Draw(3, 0);
		ID3D11ShaderResourceView* none[2]{};
		context->PSSetShaderResources(0, 1, none);
		context->PSSetShaderResources(4, 1, none);
		context->PSSetShaderResources(43, 2, none);
		Pack(context, *packer, a_out);
		return Done();
	}

	bool BurnSlopes(const std::vector<mesh::Mesh>& a_receiver, ID3D11RenderTargetView* a_target, ID3D11RenderTargetView* a_gradient, std::string& a_error)
	{
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		ContextGuard guard(immediate);
		auto* context = immediate;
		std::vector<Buffers> receiver(a_receiver.size());
		for (std::size_t i = 0; i < a_receiver.size(); ++i) {
			if (!Upload(device, a_receiver[i], receiver[i])) {
				a_error = "the body's buffers could not be created";
				return false;
			}
		}
		auto& p = g_pipeline;
		const float zero[4]{};
		context->ClearRenderTargetView(a_target, zero);
		context->ClearRenderTargetView(a_gradient, zero);
		const auto side = static_cast<float>(SizeOf(a_target));
		const D3D11_VIEWPORT view{ 0, 0, side, side, 0, 1 };
		Constants c{};
		BurnConstants(c);
		SetConstants(context, c);
		ID3D11Buffer* constants = p.constants.Get();
		context->PSSetConstantBuffers(0, 1, &constants);
		ID3D11RenderTargetView* targets[2]{ a_target, a_gradient };
		context->OMSetRenderTargets(2, targets, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &view);
		context->IASetInputLayout(p.layout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(p.vsExposure.Get(), nullptr, 0);
		context->PSSetShader(p.psBurn.Get(), nullptr, 0);
		for (const auto& b : receiver) {
			const UINT stride = sizeof(mesh::Vertex), offset = 0;
			ID3D11Buffer* vertices = b.vertices.Get();
			context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
			context->IASetIndexBuffer(b.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
			context->DrawIndexed(b.count, 0, 0);
		}
		return Done();
	}

	float& CrackSize()
	{
		return g_crackSize;
	}

	float& CrackWidth()
	{
		return g_crackWidth;
	}

	float& CrackDepth()
	{
		return g_crackDepth;
	}

	float& BlisterSize()
	{
		return g_blisterSize;
	}

	float& BlisterDensity()
	{
		return g_blisterDensity;
	}

	float& BurnStrength()
	{
		return g_burnStrength;
	}

	bool Exposure(const std::vector<mesh::Mesh>& a_receiver, const std::vector<mesh::Mesh>& a_casters, ID3D11Texture2D* a_mask, std::string& a_error)
	{
		ID3D11DeviceContext* immediate = nullptr;
		auto* device = Device(&immediate, a_error);
		if (!device) {
			return false;
		}
		auto& p = g_pipeline;
		if (a_receiver.empty()) {
			a_error = "the body has no skin shapes";
			return false;
		}

		// The armor's triangles, each with its see-through texture when it has one
		std::vector<Tri> tris;
		std::vector<ID3D11ShaderResourceView*> textures;
		std::uint32_t solid = 0;
		for (const auto& m : a_casters) {
			float texture = -1.f;
			const auto* renderer = m.diffuse ? m.diffuse->rendererTexture : nullptr;
			if (auto* view = renderer ? reinterpret_cast<ID3D11ShaderResourceView*>(renderer->resourceView) : nullptr) {
				auto it = std::ranges::find(textures, view);
				if (it == textures.end() && textures.size() < kTextures) {
					textures.push_back(view);
					it = textures.end() - 1;
				}
				if (it != textures.end()) {
					texture = static_cast<float>(it - textures.begin());
				} else {
					++solid;
				}
			}
			for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
				const auto& a = m.vertices[m.indices[i]];
				const auto& b = m.vertices[m.indices[i + 1]];
				const auto& c = m.vertices[m.indices[i + 2]];
				tris.push_back({ { a.px, a.py, a.pz, 0 }, { b.px, b.py, b.pz, 0 }, { c.px, c.py, c.pz, 0 }, { a.u, a.v, b.u, b.v }, { c.u, c.v, texture, g_minAlpha } });
			}
		}
		if (solid > 0) {
			spdlog::warn("bake: past {} see-through textures; {} armor shapes cover solid", kTextures, solid);
		}
		std::vector<Node> nodes;
		if (tris.empty()) {
			// Nothing worn: one empty leaf the rays never enter
			nodes.push_back(Node{ { 1, 1, 1 }, 0, { -1, -1, -1 }, 0 });
			tris.push_back(Tri{});
		} else {
			Build(tris, nodes);
		}
		auto nodeView = Structured(device, nodes);
		auto triView = Structured(device, tris);
		if (!nodeView || !triView) {
			a_error = "the armor's ray buffers could not be created";
			return false;
		}

		std::vector<Buffers> receiver(a_receiver.size());
		for (std::size_t i = 0; i < a_receiver.size(); ++i) {
			if (!Upload(device, a_receiver[i], receiver[i])) {
				a_error = "the body's buffers could not be created";
				return false;
			}
		}

		ContextGuard guard(immediate);
		auto* context = immediate;
		// The blur grid round the body: a voxel of kVoxel, larger when the body would need more than kVoxels
		float lo[3]{ FLT_MAX, FLT_MAX, FLT_MAX }, hi[3]{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
		for (const auto& m : a_receiver) {
			for (const auto& v : m.vertices) {
				const float at[3]{ v.px, v.py, v.pz };
				for (int axis = 0; axis < 3; ++axis) {
					lo[axis] = (std::min)(lo[axis], at[axis]);
					hi[axis] = (std::max)(hi[axis], at[axis]);
				}
			}
		}
		float voxel = kVoxel;
		std::int32_t size[3]{};
		for (;; voxel *= 1.25f) {
			for (int axis = 0; axis < 3; ++axis) {
				size[axis] = static_cast<std::int32_t>(std::ceil((hi[axis] - lo[axis]) / voxel)) + 2;
			}
			if (static_cast<std::uint64_t>(size[0]) * size[1] * size[2] <= kVoxels) {
				break;
			}
		}
		const auto voxels = static_cast<UINT>(size[0] * size[1] * size[2]);
		const UINT groups = (voxels + 63) / 64;
		D3D11_TEXTURE2D_DESC maskDesc{};
		a_mask->GetDesc(&maskDesc);
		const auto side = maskDesc.Width;
		if (p.size != side && !Targets(device, side, a_error)) {
			return false;
		}

		// The softening asked for; none at no width
		const auto mode = g_softness > 0.f && g_softening <= 6 ? g_softening : 0u;
		const bool bGrid = mode == 1 || mode == 2 || mode == 3 || mode == 5;

		Constants c{};
		c.params[0] = g_reach;
		c.params[1] = kUnderSkin;
		c.params[2] = 1.f;
		c.params[3] = static_cast<float>((std::max)(g_rays, 1u));
		c.sunMode[0] = static_cast<std::int32_t>(g_sunMode);
		c.sunMode[1] = g_bFadeByReach ? 1 : 0;
		c.soft[0] = static_cast<float>(mode);
		c.soft[1] = g_softness;
		c.soft[2] = std::tan(XMConvertToRadians(std::clamp(g_spread, 0.f, 80.f)));
		c.soft[3] = g_bJitter ? 1.f : 0.f;
		c.feather[0] = static_cast<float>((std::min)(g_fadeCurve, 3u));
		c.feather[1] = g_bFeatherByCloth ? 1.f : 0.f;
		c.feather[2] = g_bFeatherByLine ? 1.f : 0.f;
		c.feather[3] = (std::max)(g_minWidth, 0.f);
		c.noise[0] = (std::max)(g_noiseStrength, 0.f);
		c.noise[1] = 1.f / (std::max)(g_noiseSize, 0.01f);
		c.noise[2] = (std::max)(g_wobble, 0.f);
		c.noise[3] = 1.f / (std::max)(g_wobbleSize, 0.01f);
		c.patch[0] = std::clamp(g_patchStrength, 0.f, 1.f);
		c.patch[1] = 1.f / (std::max)(g_patchSize, 0.01f);
		const bool bSmooth = mode != 0 || c.noise[0] > 0.f || c.patch[0] > 0.f;
		c.jump[1] = static_cast<std::int32_t>(side);
		Suns(c);
		for (int axis = 0; axis < 3; ++axis) {
			c.gridLo[axis] = lo[axis] - voxel;
			c.gridSize[axis] = size[axis];
		}
		c.gridLo[3] = 1.f / voxel;
		SetConstants(context, c);

		// The grid: fixed point sums the texels add into, then what each softening reads and the passes go between
		struct Grid
		{
			ComPtr<ID3D11Buffer> buffer;
			ComPtr<ID3D11UnorderedAccessView> uav;
			ComPtr<ID3D11ShaderResourceView> srv;
		};
		const auto structured = [&](UINT a_stride, Grid& a_out) {
			const D3D11_BUFFER_DESC desc{ voxels * a_stride, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, a_stride };
			D3D11_UNORDERED_ACCESS_VIEW_DESC uav{ DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER };
			uav.Buffer.NumElements = voxels;
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{ DXGI_FORMAT_UNKNOWN, D3D11_SRV_DIMENSION_BUFFER };
			srv.Buffer.NumElements = voxels;
			return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &a_out.buffer)) && SUCCEEDED(device->CreateUnorderedAccessView(a_out.buffer.Get(), &uav, &a_out.uav)) &&
			       SUCCEEDED(device->CreateShaderResourceView(a_out.buffer.Get(), &srv, &a_out.srv));
		};
		ComPtr<ID3D11Buffer> splatBuffer;
		ComPtr<ID3D11UnorderedAccessView> splatUAV;
		Grid exposures[2], distances[2], seedGrid, nears[2];
		if (bGrid) {
			D3D11_BUFFER_DESC desc{ voxels * 32, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 };
			D3D11_UNORDERED_ACCESS_VIEW_DESC raw{ DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER };
			raw.Buffer.NumElements = voxels * 8;
			raw.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
			bool ok = SUCCEEDED(device->CreateBuffer(&desc, nullptr, &splatBuffer)) && SUCCEEDED(device->CreateUnorderedAccessView(splatBuffer.Get(), &raw, &splatUAV));
			ok = ok && structured(8, exposures[0]);
			ok = ok && ((mode != 1 && mode != 2) || structured(8, exposures[1]));
			ok = ok && (mode != 5 || (structured(8, distances[0]) && structured(8, distances[1])));
			ok = ok && (mode != 3 || (structured(16, seedGrid) && structured(4, nears[0]) && structured(4, nears[1])));
			if (!ok) {
				a_error = std::format("the softening grid ({}x{}x{}) could not be created", size[0], size[1], size[2]);
				return false;
			}
		}
		// The texture's jump flood: each texel's nearest covered texel, x | y << 16
		ComPtr<ID3D11Texture2D> nearTextures[2];
		ComPtr<ID3D11UnorderedAccessView> nearTexUAVs[2];
		ComPtr<ID3D11ShaderResourceView> nearTexSRVs[2];
		ComPtr<ID3D11Texture2D> crossTexture;  // where the tan line crosses, from each seed texel
		ComPtr<ID3D11UnorderedAccessView> crossUAV;
		ComPtr<ID3D11ShaderResourceView> crossSRV;
		if (mode == 4) {
			const D3D11_TEXTURE2D_DESC desc{ side, side, 1, 1, DXGI_FORMAT_R32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			bool ok = true;
			for (int i = 0; i < 2; ++i) {
				ok = ok && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &nearTextures[i])) && SUCCEEDED(device->CreateUnorderedAccessView(nearTextures[i].Get(), nullptr, &nearTexUAVs[i])) &&
				     SUCCEEDED(device->CreateShaderResourceView(nearTextures[i].Get(), nullptr, &nearTexSRVs[i]));
			}
			auto crossDesc = desc;
			crossDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
			ok = ok && SUCCEEDED(device->CreateTexture2D(&crossDesc, nullptr, &crossTexture)) && SUCCEEDED(device->CreateUnorderedAccessView(crossTexture.Get(), nullptr, &crossUAV)) &&
			     SUCCEEDED(device->CreateShaderResourceView(crossTexture.Get(), nullptr, &crossSRV));
			if (!ok) {
				a_error = std::format("the softening's {0}x{0} textures could not be created", side);
				return false;
			}
		}

		const D3D11_VIEWPORT maskView{ 0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1 };
		const float zero[4]{};
		context->ClearRenderTargetView(p.accumRTV.Get(), zero);
		context->ClearRenderTargetView(p.positionsRTV.Get(), zero);
		ID3D11RenderTargetView* exposureTargets[2]{ p.accumRTV.Get(), p.positionsRTV.Get() };
		context->OMSetRenderTargets(2, exposureTargets, nullptr);
		context->OMSetDepthStencilState(p.depthOff.Get(), 0);
		context->OMSetBlendState(p.max.Get(), nullptr, 0xFFFFFFFF);
		context->RSSetState(p.noCull.Get());
		context->RSSetViewports(1, &maskView);
		context->IASetInputLayout(p.layout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ID3D11Buffer* constants = p.constants.Get();
		context->VSSetConstantBuffers(0, 1, &constants);
		context->PSSetConstantBuffers(0, 1, &constants);
		ID3D11SamplerState* sampler = p.linearSampler.Get();
		context->PSSetSamplers(0, 1, &sampler);
		ID3D11ShaderResourceView* rays[2]{ nodeView.Get(), triView.Get() };
		context->PSSetShaderResources(1, 2, rays);
		if (!textures.empty()) {
			context->PSSetShaderResources(4, static_cast<UINT>(textures.size()), textures.data());
		}
		context->VSSetShader(p.vsExposure.Get(), nullptr, 0);
		context->PSSetShader(p.psExposure.Get(), nullptr, 0);
		for (const auto& b : receiver) {
			const UINT stride = sizeof(mesh::Vertex), offset = 0;
			ID3D11Buffer* vertices = b.vertices.Get();
			context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
			context->IASetIndexBuffer(b.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
			context->DrawIndexed(b.count, 0, 0);
		}

		constexpr UINT kViews = kTextures + 11;  // every SRV slot the shaders read, t0 to t42
		ID3D11ShaderResourceView* none[kViews]{};
		ID3D11UnorderedAccessView* noUAVs[7]{};
		context->PSSetShaderResources(0, kViews, none);
		context->OMSetRenderTargets(0, nullptr, nullptr);

		context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		context->IASetInputLayout(nullptr);
		context->VSSetShader(p.vsFull.Get(), nullptr, 0);
		ID3D11ShaderResourceView* texels[2]{ p.accumSRV.Get(), p.positionsSRV.Get() };
		context->CSSetConstantBuffers(0, 1, &constants);
		// One compute pass: its inputs at their slots, its outputs at theirs, all taken off after
		const auto run = [&](ID3D11ComputeShader* a_shader, std::initializer_list<std::pair<UINT, ID3D11ShaderResourceView*>> a_in,
							 std::initializer_list<std::pair<UINT, ID3D11UnorderedAccessView*>> a_out, UINT a_x, UINT a_y) {
			for (auto [slot, view] : a_in) {
				context->CSSetShaderResources(slot, 1, &view);
			}
			for (auto [slot, view] : a_out) {
				context->CSSetUnorderedAccessViews(slot, 1, &view, nullptr);
			}
			context->CSSetShader(a_shader, nullptr, 0);
			context->Dispatch(a_x, a_y, 1);
			context->CSSetUnorderedAccessViews(0, 7, noUAVs, nullptr);
			context->CSSetShaderResources(0, kViews, none);
		};

		int exposureAt = 0, distanceAt = 0, nearAt = 0, texAt = 0;
		if (bGrid) {
			// The texels added into the grid
			const UINT clear[4]{};
			context->ClearUnorderedAccessViewUint(splatUAV.Get(), clear);
			run(p.csSplat.Get(), { { 3, texels[0] }, { 36, texels[1] } }, { { 0, splatUAV.Get() } }, side / 8, side / 8);
			run(p.csUnpack.Get(), {}, { { 0, splatUAV.Get() }, { 1, exposures[0].uav.Get() }, { 2, distances[0].uav.Get() }, { 3, seedGrid.uav.Get() } }, groups, 1);
		}
		// A gaussian over the grid along x, y and z; where the result ended
		const auto blur = [&](Grid (&a_grids)[2], float a_sigma) {
			c.blur[0] = a_sigma / voxel;
			c.blur[1] = std::ceil(3.f * c.blur[0]);
			int from = 0;
			for (int axis = 0; axis < 3; ++axis, from ^= 1) {
				c.gridSize[3] = axis;
				SetConstants(context, c);
				run(p.csBlur.Get(), { { 37, a_grids[from].srv.Get() } }, { { 1, a_grids[from ^ 1].uav.Get() } }, groups, 1);
			}
			return from;
		};
		if (mode == 1 || mode == 2) {
			exposureAt = blur(exposures, g_softness);
		}
		if (mode == 5) {
			distanceAt = blur(distances, kClothSearch);
		}
		if (mode == 3) {
			run(p.csSeedInit.Get(), { { 38, seedGrid.srv.Get() } }, { { 4, nears[0].uav.Get() } }, groups, 1);
			int step = 1;
			while (step * 2 < (std::max)({ size[0], size[1], size[2] })) {
				step *= 2;
			}
			// Halving steps, then one more of 1 for the misses the halving leaves
			for (; ; step = step > 1 ? step / 2 : 0) {
				c.jump[0] = (std::max)(step, 1);
				SetConstants(context, c);
				run(p.csJump.Get(), { { 38, seedGrid.srv.Get() }, { 39, nears[nearAt].srv.Get() } }, { { 4, nears[nearAt ^ 1].uav.Get() } }, groups, 1);
				nearAt ^= 1;
				if (step == 0) {
					break;
				}
			}
		}
		if (mode == 4) {
			c.jump[1] = static_cast<std::int32_t>(side);
			SetConstants(context, c);
			run(p.csTexInit.Get(), { { 3, texels[0] } }, { { 5, nearTexUAVs[0].Get() }, { 6, crossUAV.Get() } }, side / 8, side / 8);
			for (std::uint32_t step = side / 2; ; step = step > 1 ? step / 2 : 0) {
				c.jump[0] = static_cast<std::int32_t>((std::max)(step, 1u));
				SetConstants(context, c);
				run(p.csTexJump.Get(), { { 40, nearTexSRVs[texAt].Get() } }, { { 5, nearTexUAVs[texAt ^ 1].Get() } }, side / 8, side / 8);
				texAt ^= 1;
				if (step == 0) {
					break;
				}
			}
		}
		context->CSSetShader(nullptr, nullptr, 0);
		c.jump[1] = static_cast<std::int32_t>(side);
		SetConstants(context, c);

		if (bSmooth) {
			// Each texel softened, read back from what the passes left
			ID3D11RenderTargetView* smooth = p.smoothRTV.Get();
			context->OMSetRenderTargets(1, &smooth, nullptr);
			context->PSSetShader(p.psSmooth.Get(), nullptr, 0);
			ID3D11ShaderResourceView* reads[9]{ texels[1], exposures[exposureAt].srv.Get(), seedGrid.srv.Get(), nears[nearAt].srv.Get(), nearTexSRVs[texAt].Get(),
				distances[distanceAt].srv.Get(), crossSRV.Get() };
			context->PSSetShaderResources(3, 1, &texels[0]);
			context->PSSetShaderResources(36, 7, reads);
			context->Draw(3, 0);
			context->PSSetShaderResources(0, kViews, none);
		}

		// Resolved, the islands' edges padded
		ID3D11RenderTargetView* resolved = p.resolvedRTV.Get();
		context->OMSetRenderTargets(1, &resolved, nullptr);
		context->PSSetShader(p.psResolve.Get(), nullptr, 0);
		ID3D11ShaderResourceView* smoothView = bSmooth ? p.smoothSRV.Get() : p.accumSRV.Get();
		context->PSSetShaderResources(3, 1, &smoothView);
		context->Draw(3, 0);
		context->PSSetShaderResources(3, 1, none);
		context->OMSetRenderTargets(0, nullptr, nullptr);

		// Packed into BC4 blocks, copied into the mask
		ID3D11ShaderResourceView* resolvedView = p.resolvedSRV.Get();
		ID3D11UnorderedAccessView* blocks = p.blocksUAV.Get();
		ID3D11UnorderedAccessView* noBlocks = nullptr;
		context->CSSetShaderResources(0, 1, &resolvedView);
		context->CSSetUnorderedAccessViews(7, 1, &blocks, nullptr);
		context->CSSetShader(p.csEncode.Get(), nullptr, 0);
		context->Dispatch((side / 4 + 7) / 8, (side / 4 + 7) / 8, 1);
		context->CSSetUnorderedAccessViews(7, 1, &noBlocks, nullptr);
		context->CSSetShaderResources(0, 1, none);
		context->CSSetShader(nullptr, nullptr, 0);
		context->CopySubresourceRegion(a_mask, 0, 0, 0, 0, p.blocks.Get(), 0, nullptr);
		return Done();
	}
}
