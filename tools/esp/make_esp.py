"""DynamicSunExposure.esp (ESL-flagged): the tan spells, made from vanilla records.

    python make_esp.py <Skyrim.esm> <out DynamicSunExposure.esp>

What it holds (form ids local to the plugin, 0x800 up):
  DSE_AimedProjectile    Firebolt's projectile, invisible (Effects\\FXEmptyObject.nif), no light, sound, explosion
  DSE_FullTanSelf        Oakflesh's effect (on the caster, fire and forget) as a script effect that does nothing itself
  DSE_ClearTanSelf       the same
  DSE_FullTanAimed       Firebolt's effect (aimed, fire and forget), the same
  DSE_ClearTanAimed      the same
  one spell per effect: "Tan: full" and "Tan: clear", on oneself and aimed. The DLL finds the effects by form id and
  tans or clears whom they land on.
  DSE_SunExposureMult    a keyword: any mod's effect carrying it multiplies how fast its target tans by its magnitude
  DSE_TanRecoveryMult    a keyword: the same for how fast the tan fades
  DSE_SunExposure        Oakflesh's effect with the first keyword, and a spell: twice as fast for a minute, on oneself
  DSE_TanRecovery        the same with the second
  DSE_Sunbathe           Healing's effect (concentration, on the caster) with the first keyword, and a spell: 1000 times as fast while held
  DSE_FadeTan            the same with the second keyword: the tan fades 1000 times as fast while held
  DSE_ArtificialSun      a keyword: any mod's effect carrying it is sun on its target of its magnitude (0 to 1), indoors or at night
  DSE_BlockSun           a keyword: any mod's effect carrying it keeps all sun off its target
  DSE_ArtificialSunSelf  Healing's effect with the first, and a spell: full sun while held
  DSE_BlockSunSelf       the same with the second: no sun while held
  DSE_TanFaction         a faction, hidden: an actor's rank in it is its tan level, 0 to 100, set by the DLL

Each record is a vanilla one's subrecords with only what must differ changed (its id, its name, its references), so the
binary layouts are the game's own. The plugin is not localized: names are inline strings.
"""
import struct
import sys

from esm import Plugin

OAKFLESH, FIREBOLT, HEALING = 0x0005AD5C, 0x00012FD0, 0x00012FCC
PLAIN_FACTION = 0x000D66FD  # CWMission04PrisonerFreedFaction: no relations, no vendor
TAN_FACTION = (0x824, "DSE_TanFaction")
PROJECTILE = 0x800
KEYWORDS = [  # (form id, editor id)
    (0x820, "DSE_SunExposureMult"),
    (0x821, "DSE_TanRecoveryMult"),
    (0x822, "DSE_ArtificialSun"),
    (0x823, "DSE_BlockSun"),
]
EFFECTS = [  # (form id, editor id, name, source spell, aimed, keyword)
    (0x801, "DSE_FullTanSelf", "Tan", OAKFLESH, False, None),
    (0x802, "DSE_ClearTanSelf", "Tan", OAKFLESH, False, None),
    (0x803, "DSE_FullTanAimed", "Tan", FIREBOLT, True, None),
    (0x804, "DSE_ClearTanAimed", "Tan", FIREBOLT, True, None),
    (0x805, "DSE_SunExposure", "Sun exposure", OAKFLESH, False, 0x820),
    (0x806, "DSE_TanRecovery", "Tan recovery", OAKFLESH, False, 0x821),
    (0x807, "DSE_Sunbathe", "Sunbathe", HEALING, False, 0x820),
    (0x808, "DSE_FadeTan", "Fade tan", HEALING, False, 0x821),
    (0x809, "DSE_ArtificialSunSelf", "Artificial sun", HEALING, False, 0x822),
    (0x80A, "DSE_BlockSunSelf", "Block sun", HEALING, False, 0x823),
]
SPELLS = [  # (form id, editor id, name, description, effect, magnitude, duration)
    (0x810, "DSE_FullTanSelfSpell", "Tan: full (self)", "Tans you fully under every outfit your tan remembers and the one you wear.", 0x801, 0.0, 0),
    (0x811, "DSE_ClearTanSelfSpell", "Tan: clear (self)", "Clears your tan.", 0x802, 0.0, 0),
    (0x812, "DSE_FullTanAimedSpell", "Tan: full (aimed)", "Tans the actor it hits fully under every outfit its tan remembers and the one it wears.", 0x803, 0.0, 0),
    (0x813, "DSE_ClearTanAimedSpell", "Tan: clear (aimed)", "Clears the tan of the actor it hits.", 0x804, 0.0, 0),
    (0x814, "DSE_SunExposureSpell", "Sun exposure: double (self)", "For a minute you tan twice as fast in the sun.", 0x805, 2.0, 60),
    (0x815, "DSE_TanRecoverySpell", "Tan recovery: double (self)", "For a minute your tan fades twice as fast.", 0x806, 2.0, 60),
    (0x816, "DSE_SunbatheSpell", "Sunbathe (self)", "While held, you tan 1000 times as fast in the sun.", 0x807, 1000.0, 0),
    (0x817, "DSE_FadeTanSpell", "Fade tan (self)", "While held, your tan fades 1000 times as fast.", 0x808, 1000.0, 0),
    (0x818, "DSE_ArtificialSunSpell", "Artificial sun (self)", "While held, full sun reaches you, indoors or at night.", 0x809, 1.0, 0),
    (0x819, "DSE_BlockSunSpell", "Block sun (self)", "While held, no sun reaches you.", 0x80A, 1.0, 0),
]
OURS = 0x01000000  # our records' file index: after the one master
EMPTY_MODEL = b"Effects\\FXEmptyObject.nif\x00"


def z(text):
    return text.encode("utf-8") + b"\x00"


def sub(tag, data):
    return tag + struct.pack("<H", len(data)) + data


def record(tag, form_id, subs, flags=0):
    body = b"".join(sub(t, d) for t, d in subs)
    return tag + struct.pack("<IIIIHH", len(body), flags, form_id, 0, 44, 0) + body


def group(tag, records):
    body = b"".join(records)
    return b"GRUP" + struct.pack("<I4sIHHHH", 24 + len(body), tag, 0, 0, 0, 0, 0) + body


def u32(data, offset, value):
    data = bytearray(data)
    struct.pack_into("<I", data, offset, value)
    return bytes(data)


def effect_of(plugin, spell, index):
    _, _, subs = plugin.subrecords(spell)
    efids = [struct.unpack("<I", d)[0] for t, d in subs if t == b"EFID"]
    return efids[index]


def projectile(plugin, source, edid):
    """A vanilla projectile, invisible: an empty model, no light, muzzle light, explosion, sounds or decal."""
    _, _, subs = plugin.subrecords(source)
    out = []
    for tag, data in subs:
        if tag == b"EDID":
            data = z(edid)
        elif tag == b"MODL":
            data = EMPTY_MODEL
        elif tag in (b"MODT", b"NAM1", b"NAM2"):
            continue  # (the model's textures, the muzzle flash model)
        elif tag == b"DATA":
            # flags, type, gravity, speed, range, light 16, muzzle light 20, ..., explosion 36, sound 40, ...,
            # countdown sound 56, disable sound 60, default weapon 64, ..., decal 84, collision layer 88
            for offset in (16, 20, 36, 40, 56, 60, 84):
                data = u32(data, offset, 0)
        out.append((tag, data))
    return out


def effect(plugin, source, edid, name, projectile_id, keyword=None):
    """A vanilla effect as a script effect that does nothing itself: aimed with our projectile or on the caster, no
    art, shader, light, explosion, sounds, perk or image space; not hostile (no aggression, no crime). With a keyword,
    it carries ours alone."""
    _, _, subs = plugin.subrecords(source)
    out = []
    for tag, data in subs:
        if tag == b"DATA" and keyword:
            out += [(b"KSIZ", struct.pack("<I", 1)), (b"KWDA", struct.pack("<I", OURS | keyword))]
        if tag == b"EDID":
            data = z(edid)
        elif tag == b"FULL":
            data = z(name)
        elif tag == b"DNAM":
            data = z("")
        elif tag == b"SNDD":
            data = b""
        elif tag in (b"KSIZ", b"KWDA", b"CTDA", b"VMAD"):
            continue
        elif tag == b"DATA":
            flags = struct.unpack_from("<I", data, 0)[0] & ~0x1 & ~0x4  # not hostile, not detrimental
            data = u32(data, 0, flags)
            data = u32(data, 8, 0)    # associated item
            data = u32(data, 24, 0)   # light
            data = u32(data, 32, 0)   # hit shader
            data = u32(data, 36, 0)   # enchant shader
            data = u32(data, 64, 1)   # archetype: script
            data = u32(data, 68, 0xFFFFFFFF)  # primary actor value: none
            data = u32(data, 72, OURS | projectile_id if projectile_id else 0)
            data = u32(data, 76, 0)   # explosion
            for offset in (92, 96, 100, 108, 116, 120, 124, 128, 132, 136):  # arts, impacts, dual cast, visuals, ability, imod, perk
                data = u32(data, offset, 0)
        out.append((tag, data))
    return out


def faction(plugin, source, edid):
    # Hidden from the player, its ranks left out: a rank needs no rank record to be held
    _, _, subs = plugin.subrecords(source)
    out = []
    for tag, data in subs:
        if tag == b"EDID":
            data = z(edid)
        elif tag == b"DATA":
            data = struct.pack("<I", 1)
        elif tag in (b"RNAM", b"MNAM", b"FNAM", b"FULL"):
            continue
        out.append((tag, data))
    return out


def spell(plugin, source, edid, name, description, effect_id, magnitude, duration):
    """A vanilla spell's casting (its SPIT: casting type, delivery, charge), free, with our one effect."""
    _, _, subs = plugin.subrecords(source)
    out = []
    for tag, data in subs:
        if tag == b"EDID":
            data = z(edid)
        elif tag == b"FULL":
            data = z(name)
        elif tag == b"DESC":
            data = z(description)
        elif tag in (b"EFID", b"EFIT", b"CTDA"):
            continue
        elif tag == b"SPIT":
            cost, flags = struct.unpack_from("<II", data, 0)
            data = struct.pack("<II", 0, flags | 0x1) + data[8:32] + struct.pack("<I", 0)  # free (manual cost), no casting perk
        out.append((tag, data))
    out += [(b"EFID", struct.pack("<I", OURS | effect_id)), (b"EFIT", struct.pack("<fII", magnitude, 0, duration))]
    return out


def main():
    skyrim, target = sys.argv[1], sys.argv[2]
    plugin = Plugin(skyrim)
    aimed_source = effect_of(plugin, FIREBOLT, 0)  # FireDamageFFAimed
    aimed_projectile = struct.unpack_from("<I", dict(plugin.subrecords(aimed_source)[2])[b"DATA"], 72)[0]

    keywords = [record(b"KYWD", OURS | form_id, [(b"EDID", z(edid))]) for form_id, edid in KEYWORDS]
    projectiles = [record(b"PROJ", OURS | PROJECTILE, projectile(plugin, aimed_projectile, "DSE_AimedProjectile"))]
    effects = [record(b"MGEF", OURS | form_id, effect(plugin, effect_of(plugin, source, 0), edid, name, PROJECTILE if aimed else None, keyword))
               for form_id, edid, name, source, aimed, keyword in EFFECTS]
    sources = {form_id: source for form_id, _, _, source, _, _ in EFFECTS}
    spells = [record(b"SPEL", OURS | form_id, spell(plugin, sources[effect_id], edid, name, description, effect_id, magnitude, duration))
              for form_id, edid, name, description, effect_id, magnitude, duration in SPELLS]

    factions = [record(b"FACT", OURS | TAN_FACTION[0], faction(plugin, PLAIN_FACTION, TAN_FACTION[1]))]

    count = len(keywords) + len(factions) + len(projectiles) + len(effects) + len(spells)
    header = record(b"TES4", 0, [(b"HEDR", struct.pack("<fII", 1.71, count, TAN_FACTION[0] + 1)),
                                 (b"CNAM", z("DisizMod")),
                                 (b"SNAM", z("The tan spells (DynamicSunExposure.dll tans or clears whom they land on).")),
                                 (b"MAST", z("Skyrim.esm")), (b"DATA", struct.pack("<Q", 0))],
                    flags=0x200)  # ESL: no load-order slot
    with open(target, "wb") as f:
        # (The groups in the game's order: keywords, ..., factions, ..., effects, spells, ..., projectiles.)
        f.write(header + group(b"KYWD", keywords) + group(b"FACT", factions) + group(b"MGEF", effects) + group(b"SPEL", spells) + group(b"PROJ", projectiles))
    print(f"{target}: {count} records ({len(spells)} spells)")


if __name__ == "__main__":
    main()
