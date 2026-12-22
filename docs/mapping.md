# What crosses, what is derived, and what is carried

Every field either has a counterpart on the other side, is computed from
something that does, or is written into the sidecar. This file says which, for
all of them, and why in the cases where the answer is not obvious.

Three words are used precisely throughout:

- **mapped** — both games have the field; it is translated.
- **derived** — one game stores it and the other computes it at load; Dragoman
  computes it too rather than leaving it empty.
- **carried** — only one game has it. It is written into the sidecar
  (`dragoman_sidecar/` in a GD5 map, `dragoman/` inside a `.odmap`), which both
  loaders ignore, and restored on the return trip.

## The container

| Open Doctrines | Greater Diplomacy 5 |
|---|---|
| one zip archive, `.odmap` | one directory |
| `provinces.png`, `land_sea.png` | `id_map.png`, `terrain.png`, `political.png`, `cores.png` |
| ~15 JSON files keyed by province id or ISO code | `map_data.json`, `meta.json`, `history.json` |
| `scripts/*.txt` | `scripted_events` on each nation in `meta.json` |

Both loaders read a fixed list of names. Open Doctrines' is the `needed[]` array
in `Game_Loading.cpp` plus a scan for the `scripts/`, `licenses/`, `symbols/`
prefixes; GD5's is a handful of `os.path.join(load_path, …)` calls. Neither
looks at anything else, which is the property the sidecar depends on.

## Province identity

This is the part that has to be exact, and is.

Both games paint one province id per pixel and disagree only about how a pixel
spells the id:

| | packing | province id 1 |
|---|---|---|
| Open Doctrines | big-endian: `id = (R << 16) \| (G << 8) \| B` | `#000001` |
| Greater Diplomacy 5 | little-endian: `id = R \| (G << 8) \| (B << 16)` | `(1, 0, 0)` |

Checked against every province of every shipped map on both sides — 1248 of
Open Doctrines' and 2523 of GD5's — with no exception. The conversion between
the two rasters is therefore an exact swap of the red and blue channels, and
**no province is ever renumbered**. GD5 keys its province table by the string
Python prints for the colour tuple, `"(1, 0, 0)"`, spaces included.

## Provinces

| Concept | Open Doctrines | GD5 | Unciv | How |
|---|---|---|---|---|
| id | `provinces.json` key | `map_data.json` `id` | — | mapped; Unciv has no province |
| name | `provinces.json` `name` | `name` | — | mapped; sidecar only for Unciv |
| owner | `iso_a3` → `countries.json` | `owner`, a nation_data key | `startingLocations` (civs only) | mapped; see below |
| cores | — | `cores` | — | carried |
| claims | `claims.json` (per nation) | `claims` (per nation) | — | mapped |
| population | `population.json` | — | seats the starting location | carried |
| industry | `resources.json` `industry.level` | `buildings` (factories counted) | — | mapped, approximately |
| fortification | `resources.json` | `buildings` (`Fort Lvl N`) | `improvement: Fort` | mapped; Unciv has one fort, not a ladder |
| port | `ports.json` | — | — | carried |
| resources | five fixed deposits | free-form named quantities | `resource` + `resourceAmount` | carried; four of five reach Unciv |
| garrison | `armies.json` — a headcount | `units` — typed divisions | — | mapped, approximately |
| terrain | `provinces.json` `terrain` | `terrain`, 13-colour palette | `baseTerrain` + `terrainFeatures` | mapped, see below |
| aircraft | `air.json` `aircraft` | `units` of an air type | — | mapped for two roles of five |
| airfield / AA | `air.json` `structures` | — | — | carried; airfield **derived** |
| air research | `air.json` `research` | AEROSPACE flags | — | mapped, and floored |
| land/sea mask | `land_sea.png` | — (implied by sea provinces) | implied by the terrain | **carried**, see below |
| neighbours | — (derived at load) | `neighbors` | implied by the grid | **derived** |
| centre | — (derived at load) | `center` | the hex itself | **derived** |
| coastal | — | `is_coastal` | implied by the terrain | derived |

### The air force, which crosses for two roles of five

Both games grew an air force in October 2026, independently and without
either knowing. They meet at one fact: how many aircraft are at a place and
what they are for. Everything above that fact is different -- Open Doctrines
designs an aeroplane out of researched parts and flies it from an airfield of
a level, GD5 has an aeroplane as a unit on a province with a range in pixels
and no building behind it -- so the translation is narrow on purpose.

**Two roles of five have a GD5 aircraft, and no two roles share one.**

| Open Doctrines role | GD5, by the map's year | |
|---|---|---|
| `intercept` | Jet Fighter 1950+, Piston Fighter 1930+, Biplane before | mapped |
| `bombing` | Piston Bomber 1935+ | mapped |
| `escort` | — | carried |
| `ship_strike` | — | carried |
| `paradrop` | — | carried |

The three that are blank are blank because the nearest aircraft belongs to
another role. GD5 has no transport aeroplane and its naval combat does not
admit aircraft, so a paradrop or anti-ship wing would have to cross as a
bomber; and its three fighters are three GENERATIONS rather than three roles,
so in any one year there is one fighter and the interceptor already has it.
Letting two roles share an aircraft makes the return trip guess which was
which, and a guess here cannot be told apart from a mistranslation. These
wings are carried in the sidecar and come home exactly as they left -- the
same decision, for the same reason, as refusing Dyes for rubber above.

On the shipped world map that is 3,234 of 6,174 aircraft crossing as units and
2,940 carried.

### Three things Open Doctrines enforces in silence

A .odmap that merely lists aircraft loses them on loading, and says nothing.
`Game_Loading.cpp` refuses an aircraft at a province whose air structure is
not an **airfield**, clamps a listing to the airfield's capacity, and skips any
wing whose design cannot be assembled from the owner's research. So the writer
supplies all three:

- **An airfield is derived** where aircraft have one and GD5 cannot say so,
  at the smallest level that both holds the wing (12 / 30 / 60 aircraft by
  level) and flies its class (fighters want 2, bombers 3). An AA site under
  aircraft is resolved in favour of the aircraft, since aircraft without a
  field do not exist and an AA site without aircraft does.
- **A listing is clamped** to the field's capacity, and the overflow reported
  rather than written to be silently dropped.
- **Air research is floored**: a nation that owns aircraft and has researched
  nothing that builds one is granted the least it needs -- an airframe, an
  engine, a fuel tank and ordnance that counts toward the role. Every engine
  and every tank in the game is gated, so a floor short of either grants
  nothing at all. Measured on a GD5 map with 3,234 aircraft and no aerospace
  research: without the floor, 0 aircraft loaded; with it, 3,234.

Naming the deepest research node is enough in both directions: Open Doctrines'
`grantResearch` walks the dependencies itself, and GD5's AEROSPACE chain is
closed over its own requirements before it is written. Spelling out the
closure would duplicate the other game's tree and go stale the first time
either moved a node.

### Terrain now reaches Open Doctrines

A .odmap carries nothing but a land/sea raster, which is why this row said
"derived + carried" until now. It does not have to: the province loader reads
six keys out of `provinces.json` and ignores the rest, and the map editor
holds that file as a raw string and writes it back verbatim -- unlike
`countries.json`, which it rebuilds. So a `terrain` token on a province record
survives a visit to the editor, and the Unciv fork's `OdMapImport.kt` already
writes one, in exactly the thirteen-token vocabulary this library uses.

Adopting the same field and the same vocabulary is what makes the two
translators agree by construction rather than by review. There are now two
Open Doctrines-to-Unciv paths -- this library's and the game's own Kotlin --
and `OdTerrain.kt` exists because two `when` blocks facing each other had
already drifted and silently changed a quarter of a map's terrain.

### Unciv has no province, and that is most of the table

Unciv's map is a hex grid with a terrain on each hex. There is no province
object, so sixteen of the rows above have nothing to map onto and say so: an
id, a name, a core, a claim, a port and a garrison are carried in the sidecar
and nowhere else. What a hex can hold is its terrain, one resource, one
improvement, and -- on the map rather than the hex -- a starting location.

Three of those now carry something:

- **A fort** becomes Unciv's `Fort` improvement. Unciv has one fort where Open
  Doctrines has five levels and GD5 counts buildings, so the level stays in the
  sidecar. `Fort` has a `terrainsCanBeBuiltOn` list that excludes mountain,
  marsh and all water, and a fortified province that lands on one of those
  crosses without its fort rather than with an improvement the ruleset refuses.
- **A deposit** becomes a `resource`. Four of Open Doctrines' five have a
  vanilla counterpart -- gold, gemstones, metal and oil as Gold Ore, Gems, Iron
  and Oil. **Rubber has none**, and is not substituted: Civ V put rubber in a
  later ruleset, and borrowing Dyes for it would mean a map coming back had
  rubber where it had none. `terrainsCanBeFoundOn` is tight -- Gems only on
  jungle, forest or hill -- so a deposit on the wrong hex is dropped. On a
  world map that is most of them: 625 placed against 802 refused.
- **An owner** becomes a `startingLocation`. On the plain Unciv path that is
  only the nations whose ISO code matches a civilization Civ V ships --
  twelve, on a world map, and no stand-ins are invented for the rest. Writing
  an extension mod instead (`--to unciv-mod`) carries every nation as its own
  civilization, and then all 112 of them are seated on their most populous
  hex.
  Neither game records a capital, so population is the only thing in the model
  that says where a country lives. A world map seats about twenty nations and
  leaves the rest for Unciv to place, which is what it did for every map this
  library wrote before.

None of this changes a round trip. The sidecar carries the exact figures either
way, so a map that goes out to Unciv and comes back is the map that set out --
unless somebody edited it there, in which case a fort or a deposit **added** on
a hex is taken over the carried original, and one cleared is reported rather
than taken. See "Edits made in Unciv" in unciv.md for why those two directions
are not treated alike.

### Claims are not cores

GD5 stores both: a nation's `claims` and a province's `cores`. They mean
different things — what a country wants, and what it already considers its own.
Open Doctrines has only the first. Treating them as one fact invented cores
nobody had declared *and* discarded claims that happened not to be cores, so
they are kept separate: claims are mapped, cores are carried.

### Armies

Open Doctrines counts an army in people — 1,174,826 of them in one province of
the 1914 map. GD5 counts a division in hit points, 1200 for the infantry of the
same year. Dragoman uses 1000 men per point so that an army which crosses looks
like an army; the exact original figure and the division's full record (type,
attack, custom name, standing order) ride in the sidecar, so a round trip
restores them exactly and nothing is actually decided by that constant.

### The sea

The two games disagree about what the sea *is*. GD5 divides water into
provinces, gives them to a nation called Ocean, and sails fleets between them.
Open Doctrines does not put provinces in the water at all — its 1914 map has
1247 provinces and every one is land — and moves ships by latitude and longitude
over a land/sea mask.

So Dragoman draws them. When a map's water is not already made of provinces,
converting to GD5 **grows** the sea into provinces rather than cutting it:
seeds are laid on a lattice, nudged off it by a hash of their own coordinates
so the result is not a grid but is still the same every run, snapped to the
nearest water, and then grown outwards all at once through water only. Each
province is the water nearest one seed, which follows the coast instead of
being laid over it — GD5's own hand-drawn sea provinces score 0.66 on
bounding-box fill, a grid scores 1.00, and these score 0.56.

Growing through water also settles what a grid could only approximate: a
province cannot cross land, so the Mediterranean and the Atlantic are separate
however close two seeds fall, and no fleet steps over an isthmus. Water no seed
reached becomes a province per connected piece, above a minimum size — without
that floor the one- and two-pixel scraps in river mouths turned 917 sea
provinces into 1362, six hundred of which nothing could ever enter.

The world map gets 917 of them: one network of 747 that is every ocean joined
together, and 163 lakes. They are owned by `Ocean`, which is added to
the nation roster alongside — every GD5 map has that entry and no Open
Doctrines map does.

These provinces are an invention, not a translation, so their ids go into the
sidecar and the crossing back deletes exactly them: an Open Doctrines map that
has been to GD5 and returned has the provinces it started with. A sea province
the map maker has since drawn in GD5's own editor is a real one and stays.
`--no-ocean` turns the whole thing off, and then `gd5.nosea` warns instead.

Ship positions are carried and return intact regardless.

Open Doctrines places ships on an equirectangular full-globe projection —
`lon = x/w*360 − 180`, `lat = 90 − y/h*180` — which is how a fleet's position
resolves to a province and back. GD5's maps are not equirectangular and not
2:1, so a GD5 map converted to Open Doctrines renders correctly but its
latitudes and longitudes are nominal.

### An unpainted pixel means opposite things

This one is worth stating on its own, because getting it wrong is invisible
until somebody looks at the map.

| | a pixel with province id 0 means |
|---|---|
| Open Doctrines | **water.** 67% of its 1914 raster is blank and its land mask agrees to within 0.0001%: province coverage *is* the landmass, and every land pixel belongs to a province. |
| Greater Diplomacy 5 | **not painted yet.** Its map painter samples every third pixel, so the border between any two provinces is left blank — 12% of its world map, 37% of its 1914 scenario. |

Carried across unchanged, every GD5 provincial border becomes a sea channel
three pixels wide, and the continents arrive in Open Doctrines shot through
with water. So gaps are filled from the nearest province before an Open
Doctrines map is written — a breadth-first expansion from every painted pixel
at once, so each gap is claimed by the province actually nearest it — and the
mask of what was filled goes into the sidecar, so the crossing back restores
the borders exactly and the round trip still holds.

Which meaning a raster carries is decided by counting rather than by trusting
the source: if most of the map's water is covered by sea provinces then the
game that drew it paints its oceans and what is left blank is border. If the
water is mostly blank then the blanks *are* the water. The fill is also bounded
to eight pixels as a backstop, so even a misread cannot march a province colour
out across the Atlantic.

The effect on GD5's 1914 scenario: land goes from 20.3% of the map (province
interiors only) to 24.4% once borders are closed, with zero unpainted pixels
left inside the landmass — the same invariant Open Doctrines' own maps hold.


### The land and sea layer is carried, not redrawn

`land_sea.png` looks like something the model already holds -- it knows which
provinces are sea -- and it is not. The file draws the coastline **per pixel**;
the model has it **per province**, and the two disagree along every shore.

Regenerating it from the model was wrong twice over: 20,726 coastline pixels on
the world map became land, and the file grew 8.8 times, because the generated
one is truecolour where the game ships an indexed PNG.

So the original is carried, and written back byte for byte -- unless the
province raster changed on the way through, in which case a carried mask would
describe a coastline that no longer exists. A fingerprint of the raster travels
with the mask so the writer can tell those two cases apart, and a redrawn mask
is reported as `od.land_sea`.


## Nations

| Concept | Open Doctrines | GD5 | How |
|---|---|---|---|
| identity | ISO 3166 alpha-3 | the key in `nation_data` | mapped, see below |
| display name | `countries.json` `name` | `name` field | mapped |
| numeric id | `countries.json` `id` | — | preserved |
| colour | `#rrggbb` | `[r, g, b]` | mapped |
| treasury | `treasury` | `materials` | mapped |
| leader, adjective | — | `leader_name`, `leader_title`, `adjective` | carried |
| flag | a PNG path into the archive | raw 60x40 pixels, base64, in `flag_data` | mapped, see below |
| alliance / war | `relations.json` | `allied_with`, `at_war_with` | mapped |
| guarantee | `relations.json` | `guarantees` (a list on the guarantor) | mapped |
| truce | `relations.json` | `truces` (a countdown) | mapped; the turns left are carried |
| non-aggression | `relations.json` | — | carried |
| political axis | `country_compass.json` `auth` | `political_value` | mapped, scaled 10:1 |
| economic axis | `country_compass.json` `left` | — | carried |
| policies | `starting_policies.json` | `domestic_policies` | carried, both ways — see below |
| research | — (compiled into the game) | `research` per nation | **derived from the date**, see below |
| faction, manpower, fuel | — | `faction`, `manpower`, `fuel` | carried |

Unciv is not a column here because it has no nation object a map can carry.
Its civilizations come from the ruleset, not from the file, so a nation reaches
an Unciv map only as a `startingLocation` naming one of the two dozen civs Civ V
ships -- and everything else about it (treasury, flag, relations, policies,
research) rides in the sidecar. See "Unciv has no province" above.

### Treasury and materials are not the same number

Both mean "what this country has to spend", and they are scaled and seeded
differently. GD5 starts its nations with an empty stockpile and lets them
accumulate — its 1914 scenario gives 765 of 766 nations nothing at all — while
Open Doctrines expects a starting endowment, with a median of 10 and a maximum
of 712 on its own 1914 map.

Translated faithfully, zero stays zero, and a converted map bankrupts its entire
world on the first simulated turn. Dragoman reports this as `od.treasury` rather
than inventing a number and calling it a translation: the remedy is to set
starting treasuries in Open Doctrines' map editor, and only a person who knows
what the scenario is for can choose them.

### Research is not in an Open Doctrines map

It is not carried, not stored, not anywhere: Open Doctrines builds its tree in
C++ in `Game_Research.cpp` and hands out each country's starting nodes from a
hardcoded list of ISO codes — tier one (USA, CHN, GBR, FRA, DEU, JPN) gets
`fort1-3`, `ind1-5`, `port1-3`; everyone else gets `ind1` and `basic_training`.
Nothing about that reaches the `.odmap`.

Converted straight across, every nation arrived in GD5 at level zero in
everything — a stone-age 1914 with no infantry and no factories.

What both formats *do* carry is the date, and GD5 already knows what to do with
one: `queries.get_time_appropriate_research(year)` walks its tech tree and gives
each technology a level equal to the number of its introduction years that have
passed (counting the year itself for infantry, strictly before it for the rest).

Dragoman applies that rule — reading the tech tree out of
`data/json/research_template.json` **in the GD5 installation being written
into**, not from a copy kept here. A copy would go stale the moment anyone
modded a technology or moved a year, and the data is not this project's to
carry. If no installation is found beside the destination, research is left
alone and `gd5.research` says so.

A nation that arrives *with* research — anything that came from GD5 — keeps
exactly what it had. Only the empty ones are filled.

Going the other way there is nowhere to put it, so GD5's research rides in the
sidecar and returns intact.

### A flag is not a file in GD5

`flag_data` is base64 of **raw pixel bytes at exactly 60x40**, handed straight
to `pygame.image.fromstring` — RGBA when the payload is 9600 bytes, RGB when it
is 7200. It is not a PNG. Give it base64 of one and `fromstring` raises,
`decode_b64_to_surf` swallows the exception, and the nation is drawn as a blank
white rectangle.

So an Open Doctrines flag is decoded, resampled to 60x40 and written as raw
pixels. That is lossy in one direction — 60x40 is smaller than the flags Open
Doctrines ships — so the original image is kept in the sidecar and preferred on
the way home; without it, every crossing would permanently shrink a nation's
flag to GD5's icon size.

### A nation's identity is not its name

GD5 identifies a nation by the key it sits under in `nation_data`. Every
province owner, every core and every entry in `at_war_with` is that key — and
the key and the `name` field are allowed to disagree. GD5's own 1914 scenario
has two *separate* nations whose `name` field both read "German Empire".
Treating the name as the identity merges them and hands 121 provinces to
nobody, which is exactly what an earlier version of this library did.

Crossing to Open Doctrines needs an ISO code, which GD5 does not have. The
order is:

1. the code agreed on an earlier crossing, from the sidecar;
2. `src/IsoTable.inc`, 252 name → code pairs generated from the `countries.json`
   of every map Open Doctrines ships — the only authority on the codes it uses
   for nations ISO never registered (`AUH`, `OTT`, `SOV`);
3. failing both, a code invented from the name's initials, checked for
   uniqueness against every code already handed out, and then recorded in the
   sidecar so it is reused rather than reinvented.

Step 3's uniqueness check covers codes from steps 1 and 2 as well. GD5's world
map names 556 nations, and the lookup table will cheerfully give two of them the
same code; without the check the second overwrote the first.

`UNC` is a real country in both games, not a blank: Open Doctrines gives 104
provinces of its 1914 map to a nation whose ISO code is `UNC` and whose name is,
exactly, "Unclaimed". GD5 spells the same idea `"Unclaimed"` in `nation_data`.
They map onto each other; neither is treated as "no owner".


### The political axis, and why the sign is worth checking twice

Both games put a country on one authoritarian-to-libertarian line, so it
crosses. Two things make it easy to get backwards.

**The scale.** GD5's `political_value` runs -10..+10; Open Doctrines' compass
file stores `auth` over -100..+100. A factor of ten, and the model keeps the
finer of the two.

**The sign.** Positive is *authoritarian* in GD5's field and in Open Doctrines'
**file**. It is *libertarian* in Open Doctrines' in-memory `PoliticalCompass`,
whose loader negates both axes on the way in — that game once shipped without
the negation and loaded the Soviet Union as hard right, unable to enact land
reform and free to privatise. This library only ever reads the file, so no flip
belongs here. `test_politics.cpp` pins it.

GD5 has no economic axis, so `left` is carried untouched and a country arriving
from GD5 is written at `left: 0` rather than having an economic position
invented for it.

Because GD5's scale is coarser, an `auth` of 89 becomes a `political_value` of
9. Coming home, the exact 89 is restored **unless** the value actually moved in
GD5 — the sidecar remembers what the map set out with, and the map wins only
when it disagrees. Same rule as the forts.

### Policies are carried, not matched

Both games have them, and they are not the same thing. GD5 offers five domestic
policy cards gated on its axis; Open Doctrines has fifty-nine doctrines gated on
two axes, with costs, implementation times and compass shifts GD5 has no field
for. No card names, requires or does what any doctrine does.

Pairing them by what they sound like — "Total Mobilisation" against "Total
Mobilisation Economy" — would be inventing a government's programme out of a
resemblance. So each side's are carried in the sidecar and return intact, and a
conversion says so once (`gd5.policies`, `od.policies`). The axis they are both
gated on does cross, so a country at least arrives facing the right menu.

## The map itself

| Concept | Open Doctrines | GD5 | How |
|---|---|---|---|
| name, description, author, licence | `metadata.json` | — | carried |
| date | `"July 1914 AD"`, month resolution | `{day, month, year}`, month 0-based | mapped (day and turn carried) |
| scenario settings | — | `scenario_settings` | carried |
| history log | — | `history.json` | carried |

Unciv takes the name into `mapParameters.name`. Its `description` is not free
for a description: it is the only free-text field Unciv round-trips, and the
sidecar record lives there. A date has nowhere to go at all.

## Layers written

Converting **to GD5** writes `id_map.png`, `political.png` and `cores.png` from
the raster and the owner colours. `terrain.png` is passed through unchanged when
the map came from GD5 — it may hold shading the 13-colour palette does not name
— and generated from per-province terrain otherwise.

GD5's political and cores layers are not plain pictures: water is painted
`(255, 0, 255)`, which its renderer then sets as the surface's colorkey so the
terrain beneath shows through (`COLOR_CHROMA_PINK` in `data/constants.py`).
Dragoman writes that key rather than an ordinary blue, or GD5 gets an opaque
ocean pasted over its own map; and a nation whose colour is exactly the key is
nudged one step off it, the same guard `map_utils.avoid_chroma()` applies on
GD5's own side. Its stored `political.png` is otherwise a cache — shaded to
70% and regenerated by `refresh_political_map` — so it is written for
correctness rather than treated as authoritative on read.

Converting **to Open Doctrines** writes `provinces.png` and `land_sea.png`.
Land is written as 200 and sea as 40, because the game's only question of that
layer is whether the red channel exceeds 128, and those are the values its own
editor saves. `political.png` is not written at all: Open Doctrines rebuilds it
at load, and its own packer stopped shipping it for the same reason.
