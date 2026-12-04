# DCMF - Dynamic Sun Exposure

Sun tan that follows what an actor wears, for Skyrim SE and AE. An SKSE plugin working with DCMF.

Status: the base. It loads and registers the `dynamicsunexposure.level` feed with DCMF; nothing sets it yet.

## How the work is split

**DynamicSunExposure** says *where* and *how much*:

- **Where**: an exposure mask per actor and skin part (body, hands, feet, head), in that part's UV layout. It is baked
  on equip with an actor-only shadow pass: the naked body of the actor's body type in its bind pose receives, every
  worn armor shape except its own skin shapes casts, alpha-tested with its diffuse (lace lets light through) and
  two-sided (skirts). About 12 sun directions from 25° up to overhead, weighted to high sun and by the angle to the skin,
  so skin under a skirt stays pale and the hem fades softly. Actors in the same outfit on the same body share a mask.
- **How much**: `dynamicsunexposure.level`, a per-actor DCMF feed from 0 to 1, built up while the actor is outdoors in
  daylight and kept in the save (SKSE serialization).

**DCMF** says *who* and *how it looks*: a tan overlay slot shows the mask; modifiers drive its `alpha` and colour from
the feed, scaled by race, NPC, weather or anything else DCMF's conditions test (a Redguard barely tans).

DCMF is required, and the overlay is DCMF's: one overlay stack on the skin, with its order, its AE workarounds and its
channels. The mask reaches it through a texture-provider interface in DCMF's Resources API (not written yet): an
overlay item names `provider:dynamicsunexposure` instead of a DDS path, and DCMF asks for an actor's mask for a part and
layout, only for actors whose tan overlay is on.

## Building

Visual Studio 2022, x64, vcpkg (`x64-windows-static-md`):

```sh
git submodule update --init --recursive
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 \
  -DCMAKE_TOOLCHAIN_FILE=C:/Users/<you>/source/vcpkg/scripts/buildsystems/vcpkg.cmake \
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build --config Release
```

The build copies the DLL and its PDB into the MO2 mod folder `mods/DynamicSunExposure` (`DSE_DEPLOY_DIR`).

`src/API/DCMF-ResourcesAPI.h` is DCMF's header, copied as it asks; refresh it from DCMF when DCMF's changes.

## Licence

GPL-3.0-or-later; see `LICENSE` and `THIRD-PARTY.md`.
