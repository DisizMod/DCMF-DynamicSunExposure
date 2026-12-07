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
  VampireSunDamage01-04  Skyrim.esm's, overridden: each effect as before without DSE_BlockSun, weaker with it
  DSE_Sunscreen          Oakflesh's effect with DSE_BlockSun
  DSE_Potion*            sunscreen, tanning oil, instant tan, clear tan; the DLL puts them in the cities' shops
  DSE_Recipe*            one cooking pot recipe per potion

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
    (0x80B, "DSE_Sunscreen", "Sunscreen", OAKFLESH, False, 0x823),
]
DRAGONBORN = 0x01000000  # Dragonborn.esm's file index: the second master
# The hit shader each effect plays on its target
SHADERS = {
    0x805: DRAGONBORN | 0x0387D7,  # HopperAmbushFXS
    0x80B: DRAGONBORN | 0x038874,  # RieklingAmbushFXS1
    0x801: 0x00078ED3,  # AtronachFlameGlowFXS
    0x802: 0x0010BEAA,  # AlchArmorFrostFXS
}
# The effect text an item card shows, for the effects potions carry (a spell's own description shows instead)
DESCRIPTIONS = {
    0x801: "Tans you fully under every outfit your tan remembers and the one you wear.",
    0x802: "Clears your tan.",
    0x805: "You tan <mag> times as fast in the sun for <dur> seconds.",
    0x806: "Your tan fades <mag> times as fast for <dur> seconds.",
    0x80B: "No sun tans you for <dur> seconds.",
}
RESIST_FIRE25, RESTORE_STAMINA01, INVISIBILITY01, CURE_DISEASE = 0x00039B4A, 0x0003EAE5, 0x0003EB3E, 0x000AE723
POTIONS = [  # (form id, editor id, name, source potion (model, sounds, VendorItemPotion), value, effect, magnitude, duration)
    (0x830, "DSE_PotionSunscreen", "Sunscreen", RESIST_FIRE25, 30, 0x80B, 1.0, 600),
    (0x831, "DSE_PotionTanningOil", "Tanning Oil", RESTORE_STAMINA01, 30, 0x805, 10.0, 600),
    (0x832, "DSE_PotionInstantTan", "Elixir of Sunkissed Skin", INVISIBILITY01, 125, 0x801, 0.0, 1),  # 1 s: AtronachFlameGlowFXS shows only while the effect lasts
    (0x833, "DSE_PotionClearTan", "Elixir of Fair Skin", CURE_DISEASE, 125, 0x802, 0.0, 0),
]
EXTRA_EFFECTS = {0x830: [(0x806, 10.0, 600)]}  # potion: more (effect, magnitude, duration)
COOKPOT = 0x000A5CB3  # CraftingCookpot
SNOWBERRY, LAVENDER, SALT_PILE, CARROT, DWARVEN_OIL = 0x0001B3BD, 0x00045C28, 0x00034CDF, 0x00064B40, 0x000F11C0
FIRE_SALTS, DRAGONS_TONGUE, VAMPIRE_DUST, FROST_SALTS = 0x0003AD5E, 0x000889A2, 0x0003AD76, 0x0003AD5F
ORANGE_DARTWING, BLUE_DARTWING = 0x000BB956, 0x000E4F0C
RECIPES = [  # (form id, editor id, potion, [(Skyrim.esm item, count)]), at the cooking pot
    (0x840, "DSE_RecipeSunscreen", 0x830, [(SNOWBERRY, 2), (LAVENDER, 1), (SALT_PILE, 1)]),
    (0x841, "DSE_RecipeTanningOil", 0x831, [(CARROT, 2), (DWARVEN_OIL, 1)]),
    (0x842, "DSE_RecipeInstantTan", 0x832, [(ORANGE_DARTWING, 1), (FIRE_SALTS, 1), (DRAGONS_TONGUE, 1)]),
    (0x843, "DSE_RecipeClearTan", 0x833, [(BLUE_DARTWING, 1), (VAMPIRE_DUST, 1), (FROST_SALTS, 1)]),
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
# The player's vampire sun damage, stages 1 to 4, and its share left under DSE_BlockSun
VAMPIRE_SUN = [0x000C1E8B, 0x000ED09A, 0x000ED09B, 0x000ED09C]
VAMPIRE_BLOCKED = 0.5
HAS_MAGIC_EFFECT_KEYWORD = 699
OURS = 0x02000000  # our records' file index: after the two masters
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


def effect(plugin, source, edid, name, projectile_id, keyword=None, description="", shader=0):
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
            data = z(description)
        elif tag == b"SNDD":
            data = b""
        elif tag in (b"KSIZ", b"KWDA", b"CTDA", b"VMAD"):
            continue
        elif tag == b"DATA":
            flags = struct.unpack_from("<I", data, 0)[0] & ~0x1 & ~0x4  # not hostile, not detrimental
            data = u32(data, 0, flags)
            data = u32(data, 8, 0)    # associated item
            data = u32(data, 24, 0)   # light
            data = u32(data, 32, shader)  # hit shader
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


def potion(plugin, potion_id, source, edid, name, value, effect_id, magnitude, duration):
    """A vanilla potion (its model, sounds, weight, keywords) at our price, with our one effect."""
    _, _, subs = plugin.subrecords(source)
    out = []
    for tag, data in subs:
        if tag == b"EDID":
            data = z(edid)
        elif tag == b"FULL":
            data = z(name)
        elif tag in (b"EFID", b"EFIT", b"CTDA"):
            continue
        elif tag == b"ENIT":
            flags = struct.unpack_from("<I", data, 4)[0] | 0x1  # our value, not one worked out from the effect
            data = struct.pack("<iI", value, flags) + data[8:]
        out.append((tag, data))
    for effect_id, magnitude, duration in [(effect_id, magnitude, duration)] + EXTRA_EFFECTS.get(potion_id, []):
        out += [(b"EFID", struct.pack("<I", OURS | effect_id)), (b"EFIT", struct.pack("<fII", magnitude, 0, duration))]
    return out


def recipe(edid, potion_id, items):
    """A cooking pot recipe as the vanilla ones are laid out: its items, the potion, the station, one made."""
    return ([(b"EDID", z(edid)), (b"COCT", struct.pack("<I", len(items)))]
            + [(b"CNTO", struct.pack("<Ii", item, count)) for item, count in items]
            + [(b"CNAM", struct.pack("<I", OURS | potion_id)), (b"BNAM", struct.pack("<I", COOKPOT)), (b"NAM1", struct.pack("<H", 1))])


def vampire_sun(plugin, source):
    """A vanilla sun damage ability with each effect twice: as it was while no DSE_BlockSun effect is on the vampire,
    and its magnitude times VAMPIRE_BLOCKED while one is."""
    _, _, subs = plugin.subrecords(source)
    head, effects = [], []
    for tag, data in subs:
        if tag == b"EFID":
            effects.append([])
        (effects[-1] if effects else head).append((tag, data))
    out = list(head)
    for entry in effects:
        assert {tag for tag, _ in entry} <= {b"EFID", b"EFIT", b"CTDA"}, f"{source:08X}: an effect with more than conditions"
        for blocked in (0, 1):
            for tag, data in entry:
                if tag == b"EFIT" and blocked:
                    data = struct.pack("<f", struct.unpack_from("<f", data)[0] * VAMPIRE_BLOCKED) + data[4:]
                out.append((tag, data))
            # == blocked, AND, on the subject
            out.append((b"CTDA", struct.pack("<B3xfH2xIIIIi", 0, float(blocked), HAS_MAGIC_EFFECT_KEYWORD, OURS | 0x823, 0, 0, 0, -1)))
    return out


def main():
    skyrim, target = sys.argv[1], sys.argv[2]
    plugin = Plugin(skyrim)
    aimed_source = effect_of(plugin, FIREBOLT, 0)  # FireDamageFFAimed
    aimed_projectile = struct.unpack_from("<I", dict(plugin.subrecords(aimed_source)[2])[b"DATA"], 72)[0]

    keywords = [record(b"KYWD", OURS | form_id, [(b"EDID", z(edid))]) for form_id, edid in KEYWORDS]
    projectiles = [record(b"PROJ", OURS | PROJECTILE, projectile(plugin, aimed_projectile, "DSE_AimedProjectile"))]
    effects = [record(b"MGEF", OURS | form_id, effect(plugin, effect_of(plugin, source, 0), edid, name, PROJECTILE if aimed else None, keyword,
                                                       DESCRIPTIONS.get(form_id, ""), SHADERS.get(form_id, 0)))
               for form_id, edid, name, source, aimed, keyword in EFFECTS]
    sources = {form_id: source for form_id, _, _, source, _, _ in EFFECTS}
    spells = [record(b"SPEL", OURS | form_id, spell(plugin, sources[effect_id], edid, name, description, effect_id, magnitude, duration))
              for form_id, edid, name, description, effect_id, magnitude, duration in SPELLS]
    # TODO: the vampire sun override is off; add vampire_sun's records back to spells to restore it
    potions = [record(b"ALCH", OURS | form_id, potion(plugin, form_id, source, edid, name, value, effect_id, magnitude, duration))
               for form_id, edid, name, source, value, effect_id, magnitude, duration in POTIONS]
    recipes = [record(b"COBJ", OURS | form_id, recipe(edid, potion_id, items)) for form_id, edid, potion_id, items in RECIPES]

    factions = [record(b"FACT", OURS | TAN_FACTION[0], faction(plugin, PLAIN_FACTION, TAN_FACTION[1]))]

    count = len(keywords) + len(factions) + len(projectiles) + len(effects) + len(spells) + len(potions) + len(recipes)
    next_id = max(form_id for form_id, *_ in RECIPES) + 1
    header = record(b"TES4", 0, [(b"HEDR", struct.pack("<fII", 1.71, count, next_id)),
                                 (b"CNAM", z("DisizMod")),
                                 (b"SNAM", z("The tan spells (DynamicSunExposure.dll tans or clears whom they land on).")),
                                 (b"MAST", z("Skyrim.esm")), (b"DATA", struct.pack("<Q", 0)),
                                 (b"MAST", z("Dragonborn.esm")), (b"DATA", struct.pack("<Q", 0))],
                    flags=0x200)  # ESL: no load-order slot
    with open(target, "wb") as f:
        # (The groups in the game's order: keywords, ..., factions, ..., effects, spells, ..., potions, ..., recipes, projectiles.)
        f.write(header + group(b"KYWD", keywords) + group(b"FACT", factions) + group(b"MGEF", effects) + group(b"SPEL", spells)
                + group(b"ALCH", potions) + group(b"COBJ", recipes) + group(b"PROJ", projectiles))
    print(f"{target}: {count} records ({len(spells)} spells)")


if __name__ == "__main__":
    main()
