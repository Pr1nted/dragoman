/* Open Doctrines `.odmap`: one zip holding a province raster and a dozen JSON
 * objects, every one of them keyed by province id or by ISO code.
 *
 * The shape is wide rather than deep -- population.json is id -> number,
 * resources.json is id -> object, ports.json is id -> object -- so reading is
 * mostly a matter of walking the province list once and pulling the matching
 * entry out of each. Writing puts them back the same way, and the files the
 * game derives at load rather than reads (political.png above all) are not
 * written at all, which is the same decision Open Doctrines' own packer made.
 */
#include "Formats.h"
#include "Raster.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace dragoman {

namespace {



/* Men per point of GD5 unit health. Open Doctrines counts an army in people
 * -- 1174826 of them in one province of the 1914 map -- and GD5 counts a
 * division in hit points, 1200 for the infantry of the same year. The ratio
 * is what makes an army that crosses look like an army rather than an
 * absurdity; the exact original figure rides in the sidecar, so nothing is
 * actually decided by this constant on a round trip. */
constexpr double kMenPerHealth = 1000.0;

Json parseMember(const Zip& zip, const std::string& name, Report& report) {
    const ZipEntry* e = zip.find(name);
    if (!e || e->data.empty()) return Json();
    try {
        return Json::parse(e->data.begin(), e->data.end());
    } catch (const std::exception& ex) {
        report.warn("od.badjson", name + " is not valid JSON and was skipped: " + ex.what());
        return Json();
    }
}

double numberOr(const Json& j, const char* key, double fallback) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return fallback;
    return it->get<double>();
}

std::string stringOr(const Json& j, const char* key, const std::string& fallback) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

std::string idKey(int64_t id) { return std::to_string(id); }

}  // namespace

/* ------------------------------------------------------------------- read */

bool readOdMap(const std::string& path, const Options& opt, World& world, Report& report) {
    Zip zip;
    std::string err;
    if (!readZip(path, zip, err)) {
        setLastError(err);
        return false;
    }

    world.origin = 1;  /* DG_FORMAT_ODMAP */

    /* ---- metadata ---- */
    const Json meta = parseMember(zip, "metadata.json", report);
    world.name = stringOr(meta, "name", "Untitled");
    world.description = stringOr(meta, "description", "");
    world.author = stringOr(meta, "author", "");
    world.license = stringOr(meta, "license", "");
    if (!parseOdDate(stringOr(meta, "map_date", ""), world.date)) {
        report.warn("od.date", "metadata.json has no readable map_date; defaulting to January 1 AD");
    }

    /* ---- the province raster ---- */
    const ZipEntry* provPng = zip.find("provinces.png");
    if (!provPng) {
        setLastError("this .odmap has no provinces.png, so it holds no map");
        return false;
    }
    Image provImg;
    if (!decodePng(provPng->data, provImg)) {
        setLastError("provinces.png could not be decoded");
        return false;
    }
    world.width = provImg.width;
    world.height = provImg.height;
    world.raster = rasterFromOd(provImg);

    /* ---- nations ---- */
    const Json countries = parseMember(zip, "countries.json", report);
    const Json relations = parseMember(zip, "relations.json", report);
    const Json claims = parseMember(zip, "claims.json", report);
    const Json countryCompass = parseMember(zip, "country_compass.json", report);
    const Json researched = parseMember(zip, "research.json", report);
    const Json startingPolicies = parseMember(zip, "starting_policies.json", report);

    std::map<int64_t, std::string> countryIdToIso;
    if (countries.is_object()) {
        for (auto it = countries.begin(); it != countries.end(); ++it) {
            const Json& c = it.value();
            Nation n;
            n.key = stringOr(c, "iso_a3", it.key());
            n.name = stringOr(c, "name", n.key);
            n.treasury = numberOr(c, "treasury", 0.0);
            parseHexColor(stringOr(c, "color", "#808080"), n.color);

            const auto idIt = c.find("id");
            if (idIt != c.end() && idIt->is_number_integer()) {
                countryIdToIso[idIt->get<int64_t>()] = n.key;
            }

            /* The flag is a path into the archive; the bytes come with it so
             * that a destination which inlines images (GD5 base64s them) does
             * not have to go back to the file. */
            const auto flagIt = c.find("flag_actual");
            if (flagIt != c.end() && flagIt->is_object()) {
                n.flag_name = stringOr(*flagIt, "image", "");
                if (const ZipEntry* fe = zip.find(n.flag_name)) n.flag_bytes = fe->data;
            }

            /* The numeric id is kept rather than reassigned. Open Doctrines
             * hands out ids that are not a dense sequence -- Unclaimed is
             * 65534 on every shipped map -- and renumbering them rewrites
             * every province's country_id and every ship's owner into a map
             * that is subtly not the one that was read. */
            Json extra = Json::object();
            for (auto f = c.begin(); f != c.end(); ++f) {
                static const char* handled[] = {"iso_a3", "name", "color",
                                                "treasury", "flag_actual"};
                bool known = false;
                for (const char* k : handled) known = known || f.key() == k;
                if (!known) extra[f.key()] = f.value();
            }
            if (countryCompass.is_object() && countryCompass.contains(n.key)) {
                /* Carried whole, because the economic axis has no counterpart
                 * anywhere in GD5 and must come back untouched. The
                 * authoritarian axis is ALSO lifted into the model, where the
                 * other game has a field for it -- so this one value is both
                 * carried and mapped, and the writer below takes it from the
                 * model rather than from here. */
                const Json& comp = countryCompass[n.key];
                extra["country_compass"] = comp;
                if (comp.is_object() && comp.contains("auth") && comp["auth"].is_number()) {
                    n.political_axis = comp["auth"].get<double>();
                    n.has_political_axis = true;
                }
            }
            /* research.json: the field that lets GD5's research mean something
             * on this side. See docs/research.md -- the game does not read it
             * yet, but the map carries it and a crossing back restores it. */
            if (researched.is_object() && researched.contains(n.key)
                && researched[n.key].is_array()) {
                extra["research"] = researched[n.key];
            }
            if (startingPolicies.is_object()) {
                const auto sp = startingPolicies.find("starting_policies");
                if (sp != startingPolicies.end() && sp->is_object() && sp->contains(n.key)) {
                    extra["starting_policies"] = (*sp)[n.key];
                }
            }
            if (!extra.empty()) n.extra["od"] = extra;

            world.nations.push_back(std::move(n));
        }
    }

    if (relations.is_object()) {
        for (auto a = relations.begin(); a != relations.end(); ++a) {
            Nation* n = world.findNation(a.key());
            if (!n) continue;
            if (!a.value().is_object()) continue;
            for (auto b = a.value().begin(); b != a.value().end(); ++b) {
                Relation r;
                r.ally = b.value().value("ally", false);
                r.non_aggression = b.value().value("nonAggression", false);
                r.guarantee = b.value().value("guarantee", false);
                r.truce = b.value().value("truce", false);
                /* "war" is the key the GAME reads (Game_Loading.cpp) and the key
                 * every shipped map is written with. This read "atWar" and
                 * nothing else, so every war in an Open Doctrines map was
                 * dropped on the way in -- thirty of them in the world map,
                 * including Ukraine-Russia and India-Pakistan -- and the
                 * conversion said nothing, because a relation that is never
                 * read cannot be reported as lost.
                 *
                 * "atWar" is still accepted, because earlier versions of this
                 * library wrote it and those maps exist. */
                r.at_war = b.value().value("war", false) || b.value().value("atWar", false);
                n->relations[b.key()] = r;
            }
        }
    }

    /* Claims whose claimant is not a country on this map are kept anyway.
     * GD5 scenarios routinely claim territory for a nation that has already
     * been annexed out of existence -- Kaiserreich 1936 does it a dozen times
     * -- and dropping those because no roster entry matched quietly erased a
     * war aim. They are set aside and written back out unchanged. */
    Json orphanClaims = Json::object();
    if (claims.is_object()) {
        for (auto it = claims.begin(); it != claims.end(); ++it) {
            if (!it.value().is_array()) continue;
            Nation* n = world.findNation(it.key());
            for (const auto& v : it.value()) {
                if (!v.is_number_integer()) continue;
                if (n) n->claims.push_back(v.get<int64_t>());
                else orphanClaims[it.key()].push_back(v.get<int64_t>());
            }
        }
    }
    if (!orphanClaims.empty()) world.sidecar["od"]["orphan_claims"] = orphanClaims;

    /* ---- provinces ---- */
    const Json provinces = parseMember(zip, "provinces.json", report);
    const Json population = parseMember(zip, "population.json", report);
    const Json resources = parseMember(zip, "resources.json", report);
    const Json ports = parseMember(zip, "ports.json", report);
    const Json armies = parseMember(zip, "armies.json", report);
    const Json compass = parseMember(zip, "political_compass.json", report);
    const Json minorities = parseMember(zip, "minorities.json", report);

    /* No province read from a .odmap is sea.
     *
     * Open Doctrines has no such thing: water is the absence of a province,
     * not a kind of one, and land_sea.png answers per pixel rather than per
     * province. Deciding it from that layer by majority looked reasonable and
     * was wrong -- it caught fifteen provinces on the world map whose pixels
     * happen to fall under the mask, among them the Faeroes and the Isle of
     * Man, which are islands the layer does not bother to draw as land. They
     * crossed to GD5 as ocean tiles owned by Norway and by the Isle of Man.
     *
     * A .odmap CAN now say so, and when it does that is believed. Unciv's own
     * map editor exports one -- `OdMapExport.kt` writes a `terrain` token into
     * each record of provinces.json, in this library's own thirteen-token
     * vocabulary -- and Open Doctrines ignores the key while its map editor
     * holds provinces.json as text and writes it back untouched, so the field
     * survives being edited there. A map that does not carry it still has its
     * sea provinces restored from the record, as before. */

    if (provinces.is_object()) {
        for (auto it = provinces.begin(); it != provinces.end(); ++it) {
            const Json& p = it.value();
            Province prov;
            prov.id = static_cast<int64_t>(numberOr(p, "id", std::atof(it.key().c_str())));
            prov.name = stringOr(p, "name", "");
            prov.owner = stringOr(p, "iso_a3", "");
            /* Open Doctrines reads six keys out of a province record and
             * ignores the rest, so this one costs the map nothing in the game
             * and is the only place a .odmap has to put a terrain. */
            prov.terrain = stringOr(p, "terrain", "");
            if (!prov.terrain.empty() && isSeaTerrain(prov.terrain)) prov.is_sea = true;

            const std::string key = idKey(prov.id);

            if (population.is_object() && population.contains(key)
                && population[key].is_number()) {
                prov.population = population[key].get<int64_t>();
            }

            if (resources.is_object() && resources.contains(key)) {
                const Json& r = resources[key];
                for (const char* name : {"oil", "gold", "rubber", "gemstones", "metal"}) {
                    if (r.contains(name) && r[name].is_object()) {
                        Resource res;
                        res.a = numberOr(r[name], "a", 0.0);
                        res.b = numberOr(r[name], "b", 0.0);
                        if (res.a != 0.0 || res.b != 0.0) prov.resources[name] = res;
                    }
                }
                prov.fortification = static_cast<int>(numberOr(r, "fortification", 0.0));
                if (r.contains("industry") && r["industry"].is_object()) {
                    prov.industry = static_cast<int>(numberOr(r["industry"], "level", 0.0));
                    prov.extra["od_industry"] = r["industry"];
                }
            }

            if (ports.is_object() && ports.contains(key)) {
                prov.port_level = static_cast<int>(numberOr(ports[key], "level", 0.0));
            }

            /* Open Doctrines' claims are held on the nation; GD5 holds the
             * same fact on the province, as `cores`. Both shapes are filled
             * so neither writer has to go looking. */
            if (compass.is_object() && compass.contains(key)) {
                prov.extra["od_compass"] = compass[key];
            }
            if (minorities.is_object() && minorities.contains(key)) {
                prov.extra["od_minorities"] = minorities[key];
            }
            if (armies.is_object() && armies.contains(key) && armies[key].is_array()) {
                Json garrison = Json::array();
                for (const auto& a : armies[key]) {
                    Json entry = Json::object();
                    const int64_t cid = a.value("country_id", int64_t(0));
                    const auto isoIt = countryIdToIso.find(cid);
                    entry["owner"] = isoIt != countryIdToIso.end() ? isoIt->second : std::string();
                    entry["count"] = a.value("count", int64_t(0));
                    entry["health"] = a.value("count", int64_t(0)) / kMenPerHealth;
                    garrison.push_back(entry);
                }
                prov.extra["garrison"] = garrison;
            }

            world.provinces.push_back(std::move(prov));
        }
    }

    /* Both collections are put in a canonical order here, and by the GD5
     * reader too. Neither format promises one -- Open Doctrines keys these by
     * id in a JSON object and GD5 by a colour tuple -- so without this the
     * same map read through the two readers produces two orderings, and
     * anything comparing a map with itself after a crossing compares province
     * 113 against province 640. */
    std::sort(world.provinces.begin(), world.provinces.end(),
              [](const Province& a, const Province& b) { return a.id < b.id; });
    std::sort(world.nations.begin(), world.nations.end(),
              [](const Nation& a, const Nation& b) { return a.key < b.key; });

    /* A province's cores are deliberately not filled in from these claims.
     * GD5 keeps both -- a nation's `claims` and a province's `cores` -- and
     * they mean different things: what a country wants, and what it considers
     * already its own. Open Doctrines has only the first. Treating them as one
     * fact invented cores no one had declared and, worse, threw away claims
     * that happened not to be cores. Cores come back from the sidecar. */

    /* Ships are positioned by latitude and longitude rather than by province;
     * resolving them here means the GD5 writer, which knows only provinces,
     * does not have to know the projection. */
    const Json ships = parseMember(zip, "ships.json", report);
    if (ships.is_array()) {
        Json fleets = Json::array();
        for (const auto& s : ships) {
            int x = 0, y = 0;
            lonLatToPixel(s.value("lon", 0.0), s.value("lat", 0.0), world.width, world.height, x, y);
            Json entry = s;
            const int64_t cid = s.value("country_id", int64_t(0));
            const auto isoIt = countryIdToIso.find(cid);
            entry["owner"] = isoIt != countryIdToIso.end() ? isoIt->second : std::string();
            entry["province"] = provinceAt(world.raster, world.width, world.height, x, y);
            fleets.push_back(entry);
        }
        world.sidecar["od"]["ships"] = fleets;
    }

    /* ---- scripts ---- */
    for (const auto& e : zip.entries) {
        if (e.is_dir || !startsWith(e.name, "scripts/")) continue;
        ScriptSource s;
        s.name = e.name.substr(8);
        s.text = std::string(e.data.begin(), e.data.end());
        s.entrypoint = s.text.find("#OD/MapEngine/") != std::string::npos;
        world.scripts.push_back(std::move(s));
    }

    /* ---- everything the model has no field for ---- */
    if (opt.carry_sidecar) {
        static const char* modelled[] = {
            "metadata.json", "provinces.json", "countries.json", "population.json",
            "resources.json", "ports.json", "armies.json", "ships.json",
            "relations.json", "claims.json", "provinces.png", "research.json",
            "political.png", "political_compass.json", "country_compass.json",
            "minorities.json", "air.json"};
        Json carried = Json::object();
        for (const auto& e : zip.entries) {
            if (e.is_dir || startsWith(e.name, "scripts/")) continue;
            /* Our own sidecar from an earlier crossing is read separately,
             * below; carrying it as an opaque blob as well would nest one
             * inside the next on every round trip. */
            if (startsWith(e.name, kSidecarMember)) continue;
            bool known = false;
            for (const char* m : modelled) known = known || e.name == m;
            if (known) continue;
            /* JSON is carried as JSON so it stays diffable; anything else is a
             * blob. Flags already travel on their nation, but they are carried
             * here too -- a flag no country references still belongs to the map. */
            if (endsWith(e.name, ".json")) {
                try {
                    carried[e.name] = Json::parse(e.data.begin(), e.data.end());
                    continue;
                } catch (const std::exception&) { /* fall through to blob */ }
            }
            world.sidecar_blobs["od/" + e.name] = e.data;
        }
        /* WHICH RASTER THAT MASK BELONGS TO.
         *
         * land_sea.png is not reproducible from the model. The model knows
         * which PROVINCES are sea; the file draws the coastline per PIXEL, and
         * the two disagree along every shore -- seaIdsFromLandSea says so in as
         * many words. Regenerating it turned 20,726 pixels of coastline into
         * land on the world map, and made the file 8.8 times larger by writing
         * truecolour where the game ships an indexed PNG.
         *
         * So it is carried. But a carried mask is only right for the raster it
         * was drawn against: if the geography changed on the way through, the
         * mask and the provinces would disagree, and Open Doctrines reads both.
         * The hash is what lets the writer tell those two cases apart. */
        world.sidecar["od"]["land_sea_for_raster"] = rasterFingerprint(world.raster);
        world.sidecar["od"]["files"] = carried;
        world.sidecar["od"]["zip_order"] = Json::array();
        for (const auto& e : zip.entries) {
            world.sidecar["od"]["zip_order"].push_back(
                Json{{"name", e.name}, {"dir", e.is_dir}, {"mtime", e.mtime}});
        }
        readSidecarFrom(zip, world);
        restoreUnrepresentable(world, report);

        /* Terrain also says whether a province is water, and a map that
         * arrived from GD5 has one; a world that only ever set the flag has
         * had it restored just above. Either is enough. */
        for (auto& p : world.provinces) {
            if (!p.is_sea) p.is_sea = isSeaTerrain(p.terrain);
        }

        /* The borders that were filled in so Open Doctrines would not read
         * them as water are unpainted again here, so that the model holds the
         * raster the source game actually had and a crossing back to GD5
         * reproduces it pixel for pixel. */
        const auto gaps = world.sidecar_blobs.find("gaps/id_gaps.png");
        if (gaps != world.sidecar_blobs.end()) {
            Image mask;
            if (decodePng(gaps->second, mask) && mask.width == world.width
                && mask.height == world.height) {
                long restored = 0;
                for (size_t i = 0; i < world.raster.size(); ++i) {
                    if (mask.rgba[i * 4] > 128) {
                        world.raster[i] = 0;
                        ++restored;
                    }
                }
                report.info("od.unfilled",
                            "unpainted " + std::to_string(restored)
                                + " pixels that were filled in to make this map readable as an "
                                  "Open Doctrines landmass");
            }
        }
    }

    /* ---- the air layer ----
     *
     * air.json is three maps that have nothing to do with each other except
     * their subject: which province has an airfield or an AA site, which
     * province has aircraft and of what kind, and which country has been
     * granted which air research. The first two are keyed by province id and
     * the third by COUNTRY id, which is why the country table had to be read
     * before this.
     *
     * The research belongs on the nation beside the rest of its research,
     * not in a box of its own. Open Doctrines reads air research from here
     * and nowhere else -- research.json does not exist in the game at all,
     * see docs/research.md -- so this is the only research a .odmap carries
     * that the game acts on. */
    {
        const Json air = parseMember(zip, "air.json", report);
        if (air.is_object()) {
            long structures = 0, planes = 0;
            if (air.contains("structures") && air["structures"].is_object()) {
                for (auto it = air["structures"].begin(); it != air["structures"].end(); ++it) {
                    Province* prov = world.findProvince(std::atoll(it.key().c_str()));
                    if (!prov || !it.value().is_object()) continue;
                    prov->air_structure = stringOr(it.value(), "k", "");
                    prov->air_level = static_cast<int>(numberOr(it.value(), "l", 0.0));
                    prov->has_air_structure = !prov->air_structure.empty() && prov->air_level > 0;
                    if (prov->has_air_structure) ++structures;
                }
            }
            if (air.contains("aircraft") && air["aircraft"].is_object()) {
                for (auto it = air["aircraft"].begin(); it != air["aircraft"].end(); ++it) {
                    Province* prov = world.findProvince(std::atoll(it.key().c_str()));
                    if (!prov || !it.value().is_array()) continue;
                    for (const auto& g : it.value()) {
                        if (!g.is_object()) continue;
                        AirGroup group;
                        group.role = stringOr(g, "role", "");
                        group.count = static_cast<int>(numberOr(g, "n", 0.0));
                        if (!isAirRole(group.role) || group.count <= 0) continue;
                        prov->aircraft.push_back(group);
                        planes += group.count;
                    }
                    sortWings(prov->aircraft);
                }
            }
            if (air.contains("research") && air["research"].is_object()) {
                for (auto it = air["research"].begin(); it != air["research"].end(); ++it) {
                    const auto isoIt = countryIdToIso.find(std::atoll(it.key().c_str()));
                    if (isoIt == countryIdToIso.end() || !it.value().is_array()) continue;
                    Nation* nation = world.findNation(isoIt->second);
                    if (!nation) continue;
                    Json& held = nation->extra["od"]["research"];
                    if (!held.is_array()) held = Json::array();
                    /* Merge, do not append. Air research lives in air.json but
                     * a nation's carried research may already name the same
                     * nodes -- a map written by this library has them in both
                     * places -- and appending made the list grow by its own
                     * length on every visit: eight nodes became sixteen, and
                     * the round trip failed on a length nobody had changed. */
                    for (const auto& id : it.value()) {
                        if (!id.is_string()) continue;
                        bool already = false;
                        for (const auto& have : held) {
                            if (have.is_string() && have == id) {
                                already = true;
                                break;
                            }
                        }
                        if (!already) held.push_back(id);
                    }
                }
            }
            if (structures > 0 || planes > 0) {
                report.info("od.air", "read " + std::to_string(planes) + " aircraft and "
                                          + std::to_string(structures) + " air structures");
            }
        }
    }

    report.info("od.read", "read " + std::to_string(world.provinces.size()) + " provinces and "
                               + std::to_string(world.nations.size()) + " nations from " + path);
    return true;
}

/* ------------------------------------------------------------------ write */

bool writeOdMap(const std::string& path, const World& world, const Options& opt, Report& report) {
    Zip zip;

    /* A nation arriving from GD5 has a table of levelled technologies and no
     * research nodes. Translating it gives the .odmap something to carry in
     * research.json rather than only inside this library's own sidecar, which
     * is what makes the data legible to anything else that opens the map. The
     * tech tree comes from the GD5 installation the map came out of, because a
     * level means nothing without the ceiling it is measured against. */
    Json techTree = Json::object();
    const auto carriedTree = world.sidecar.find("gd5");
    if (carriedTree != world.sidecar.end() && carriedTree->contains("tech_tree")
        && (*carriedTree)["tech_tree"].is_object()) {
        techTree = (*carriedTree)["tech_tree"];
    }

    /* A nation needs a numeric id in this format and a name in the other, and
     * only one of the two games stores both. Ids are assigned in nation order
     * so that a map written twice is written the same way. */
    std::map<std::string, int64_t> isoToId;
    std::set<int64_t> usedIds;
    for (const auto& n : world.nations) {
        const auto od = n.extra.find("od");
        if (od == n.extra.end() || !od->is_object()) continue;
        const auto id = od->find("id");
        if (id == od->end() || !id->is_number_integer()) continue;
        const int64_t v = id->get<int64_t>();
        if (usedIds.insert(v).second) isoToId[n.key] = v;
    }
    int64_t nextId = 1;
    for (const auto& n : world.nations) {
        if (isoToId.count(n.key)) continue;
        while (usedIds.count(nextId)) ++nextId;
        usedIds.insert(nextId);
        isoToId[n.key] = nextId;
    }

    Json countries = Json::object();
    Json relations = Json::object();
    Json claims = Json::object();
    Json countryCompass = Json::object();
    Json startingPolicies = Json::object();
    Json researchNodes = Json::object();

    for (const auto& n : world.nations) {
        Json c = Json::object();
        const int64_t id = isoToId[n.key];
        c["id"] = id;
        c["iso_a3"] = n.key;
        c["name"] = n.name;
        c["color"] = formatHexColor(n.color);

        std::string flagName = n.flag_name;
        if (flagName.empty() && !n.flag_bytes.empty()) flagName = "flags/" + n.key + ".png";
        if (!flagName.empty()) {
            c["flag_actual"] = Json{{"image", flagName}};
            c["flag_censored"] = Json{{"image", flagName}};
            /* Only when the archive is not already carrying the original. A
             * flag that has been to GD5 and back is 60x40, and writing that
             * over the image it was made from would lose the full-size one
             * for good. */
            if (!n.flag_bytes.empty() && !world.sidecar_blobs.count("od/" + flagName)) {
                zip.put(flagName, n.flag_bytes);
            }
        }
        c["treasury"] = n.treasury;

        /* Filled in only where Open Doctrines has nothing of its own: a map
         * that already names its research keeps what it says. */
        Json nodesForNation;
        {
            const auto od = n.extra.find("od");
            const bool alreadyHas = od != n.extra.end() && od->contains("research")
                                    && (*od)["research"].is_array()
                                    && !(*od)["research"].empty();
            if (!alreadyHas && !techTree.empty()) {
                const auto gd5 = n.extra.find("gd5");
                if (gd5 != n.extra.end() && gd5->contains("research")
                    && (*gd5)["research"].is_object()) {
                    const std::vector<std::string> nodes =
                        researchNodesFromGd5((*gd5)["research"], techTree);
                    if (!nodes.empty()) nodesForNation = nodes;
                }
            }
        }
        if (!nodesForNation.is_null()) researchNodes[n.key] = nodesForNation;

        const auto extraIt = n.extra.find("od");
        if (extraIt != n.extra.end() && extraIt->is_object()) {
            for (auto f = extraIt->begin(); f != extraIt->end(); ++f) {
                if (f.key() == "country_compass") {
                    /* The carried pair is the starting point -- it is the only
                     * source for `left` -- and the modelled axis overwrites
                     * `auth`, so a value the other game changed is what lands
                     * here rather than the one the map set out with. */
                    Json comp = f.value();
                    if (n.has_political_axis) {
                        if (!comp.is_object()) comp = Json::object();
                        /* PRECISION, and why the carried value can still win.
                         *
                         * GD5's axis is a tenth as fine as this one, so a map
                         * that goes out at auth 89 arrives there as 9 and would
                         * come home as 90 -- a country whose politics drift
                         * every time it crosses, which is exactly what the
                         * round-trip test forbids.
                         *
                         * So: if the axis still says what this map's own value
                         * would have said over there, nothing changed in GD5
                         * and the exact original is restored. If it says
                         * anything else, somebody moved it and their value is
                         * the true one. Same rule as the forts. */
                        const bool hadAuth = comp.contains("auth") && comp["auth"].is_number();
                        const double original = hadAuth ? comp["auth"].get<double>() : 0.0;
                        const bool unchanged =
                            hadAuth && gd5PoliticalValueFromAxis(original)
                                           == gd5PoliticalValueFromAxis(n.political_axis);
                        comp["auth"] = unchanged ? odAuthFromAxis(original)
                                                 : odAuthFromAxis(n.political_axis);
                    }
                    countryCompass[n.key] = comp;
                    continue;
                }
                if (f.key() == "starting_policies") { startingPolicies[n.key] = f.value(); continue; }
                if (f.key() == "research") { researchNodes[n.key] = f.value(); continue; }
                c[f.key()] = f.value();
            }
        }
        /* A map that crossed FROM GD5 has an axis and no carried compass, so
         * without this the value would be read on one side and written
         * nowhere. `left` is centred because GD5 has no economic axis to have
         * an opinion about -- inventing one would be worse than admitting to
         * none. */
        if (n.has_political_axis && !countryCompass.contains(n.key)) {
            countryCompass[n.key] = Json{{"left", 0}, {"auth", odAuthFromAxis(n.political_axis)}};
        }

        countries[std::to_string(id)] = c;

        Json rel = Json::object();
        for (const auto& kv : n.relations) {
            Json r = Json::object();
            if (kv.second.ally) r["ally"] = true;
            if (kv.second.non_aggression) r["nonAggression"] = true;
            if (kv.second.guarantee) r["guarantee"] = true;
            if (kv.second.truce) r["truce"] = true;
            if (kv.second.at_war) r["war"] = true;  /* the key the game reads */
            if (!r.empty()) rel[kv.first] = r;
        }
        if (!rel.empty()) relations[n.key] = rel;
    }

    for (const auto& n : world.nations) {
        if (!n.claims.empty()) claims[n.key] = n.claims;
    }
    /* Claims held by a country that is no longer on the map, kept from the
     * read and written back where they were. */
    const auto sidecarOdIn = world.sidecar.find("od");
    if (sidecarOdIn != world.sidecar.end() && sidecarOdIn->contains("orphan_claims")) {
        const Json& orphans = (*sidecarOdIn)["orphan_claims"];
        for (auto it = orphans.begin(); it != orphans.end(); ++it) {
            if (!claims.contains(it.key())) claims[it.key()] = it.value();
        }
    }

    Json provinces = Json::object();
    Json population = Json::object();
    Json resources = Json::object();
    Json ports = Json::object();
    Json armies = Json::object();
    Json compass = Json::object();
    Json minorities = Json::object();

    std::set<uint32_t> seaIds;
    std::map<uint32_t, uint32_t> ownerColor;

    for (const auto& p : world.provinces) {
        const std::string key = idKey(p.id);
        Json j = Json::object();
        j["id"] = p.id;
        j["name"] = p.name;
        const auto idIt = isoToId.find(p.owner);
        j["country_id"] = idIt != isoToId.end() ? idIt->second : 0;
        j["iso_a3"] = p.owner;
        j["color"] = formatHexColor(static_cast<uint32_t>(p.id));
        /* The terrain Open Doctrines does not read and does not disturb. It is
         * written for the next reader -- Unciv's importer, this library on the
         * way back -- and omitted where there is none, so a map that never had
         * a terrain does not gain an empty field. */
        if (!p.terrain.empty()) j["terrain"] = p.terrain;
        provinces[key] = j;

        population[key] = p.population;

        Json r = Json::object();
        for (const char* name : {"oil", "gold", "rubber", "gemstones", "metal"}) {
            const auto it = p.resources.find(name);
            r[name] = Json{{"a", it != p.resources.end() ? it->second.a : 0.0},
                           {"b", it != p.resources.end() ? it->second.b : 0.0}};
        }
        const auto ind = p.extra.find("od_industry");
        if (ind != p.extra.end()) {
            r["industry"] = *ind;
        } else {
            r["industry"] = Json{{"level", p.industry}, {"income", 0.0},
                                 {"specialization", ""}, {"resourceIncome", 0.0},
                                 {"popIncome", 0.0}, {"popModifier", 1.0},
                                 {"fortification", 0}};
        }
        r["fortification"] = p.fortification;
        resources[key] = r;

        if (p.port_level > 0) ports[key] = Json{{"level", p.port_level}};

        const auto comp = p.extra.find("od_compass");
        if (comp != p.extra.end()) compass[key] = *comp;
        const auto min = p.extra.find("od_minorities");
        if (min != p.extra.end()) minorities[key] = *min;

        const auto gar = p.extra.find("garrison");
        if (gar != p.extra.end() && gar->is_array() && !gar->empty()) {
            Json list = Json::array();
            for (const auto& g : *gar) {
                const std::string owner = g.value("owner", std::string());
                const auto oit = isoToId.find(owner);
                int64_t count = g.value("count", int64_t(0));
                if (count == 0 && g.contains("health")) {
                    count = static_cast<int64_t>(dragoman::dgRoundToLL(
                        g["health"].get<double>() * kMenPerHealth));
                }
                list.push_back(Json{{"country_id", oit != isoToId.end() ? oit->second : 0},
                                    {"count", count}});
            }
            if (!list.empty()) armies[key] = list;
        }

        if (p.is_sea) seaIds.insert(static_cast<uint32_t>(p.id));
        const Nation* owner = world.findNation(p.owner);
        if (owner) ownerColor[static_cast<uint32_t>(p.id)] = owner->color;
    }

    /* Ships: back from provinces to latitude and longitude if the original
     * pair was not carried. */
    Json ships = Json::array();
    const auto sidecarOd = world.sidecar.find("od");
    if (sidecarOd != world.sidecar.end() && sidecarOd->contains("ships")
        && (*sidecarOd)["ships"].is_array()) {
        for (const auto& s : (*sidecarOd)["ships"]) {
            Json out = s;
            out.erase("owner");
            out.erase("province");
            const std::string owner = s.value("owner", std::string());
            const auto oit = isoToId.find(owner);
            if (oit != isoToId.end()) out["country_id"] = oit->second;
            ships.push_back(out);
        }
    }

    /* ---- the layers ----
     *
     * Open Doctrines reads an unpainted pixel as water: 67% of its 1914
     * province raster is unassigned and its land mask agrees to within a
     * rounding error, so for this format province coverage and landmass are
     * the same thing. GD5 reads the same pixel as "not painted yet" -- its map
     * painter samples every third pixel and leaves the border between any two
     * provinces blank, which is 37% of its 1914 scenario.
     *
     * Written across unchanged, every one of those borders would become a sea
     * channel three pixels wide, cutting a shipping lane along each provincial
     * boundary in Europe. So a map whose water is made of provinces -- which
     * is how we know it came from a game that paints borders -- has its gaps
     * filled from the nearest province first. The mask of what was filled goes
     * in the sidecar, so the crossing back restores the borders exactly and
     * the round trip still holds.
     */
    std::vector<uint32_t> raster = world.raster;
    std::map<std::string, std::vector<uint8_t>> extraBlobs;

    /* Which of the two meanings this raster's blank pixels carry -- border, or
     * open water -- is the same question the GD5 writer asks before inventing
     * an ocean, and it is asked through the same function so the two can never
     * disagree. Filling a map whose blanks really are the sea would turn the
     * Atlantic into land, which is exactly what an earlier version of this did
     * to every Open Doctrines map that crossed. */
    if (waterIsProvinced(world.raster, world.provinces)) {
        std::vector<uint8_t> mask;
        std::vector<uint32_t> filled = fillGaps(world.raster, world.width, world.height,
                                                /*wrap_x=*/true, &mask);
        long gaps = 0;
        for (uint8_t m : mask) {
            if (m) ++gaps;
        }
        if (gaps > 0) {
            raster = std::move(filled);
            extraBlobs["gaps/id_gaps.png"] = encodePngGray(mask, world.width, world.height);
            report.info("od.filled",
                        "filled " + std::to_string(gaps)
                            + " unpainted pixels from their nearest province, because Open "
                              "Doctrines reads an unpainted pixel as open water");
        }
    }

    const Image provImg = rasterToOd(raster, world.width, world.height);
    zip.put("provinces.png", encodePng(provImg));
    /* The original mask when it still belongs to this raster, and a generated
     * one otherwise. Reusing it keeps the pixel-resolution coastline the model
     * cannot hold, and keeps the game's own compact indexed PNG rather than
     * replacing it with truecolour. */
    bool wroteCarriedMask = false;
    const auto carriedMask = world.sidecar_blobs.find("od/land_sea.png");
    if (carriedMask != world.sidecar_blobs.end() && !carriedMask->second.empty()) {
        const auto forRaster = world.sidecar.find("od");
        const std::string want =
            forRaster != world.sidecar.end() && forRaster->is_object()
                ? forRaster->value("land_sea_for_raster", std::string())
                : std::string();
        /* world.raster, NOT the local `raster`: the writer may have filled
         * gaps into its own copy a moment ago, and fingerprinting that would
         * compare the model's raster on the way in against a modified one on
         * the way out, so the mask would never be reused at all. */
        if (!want.empty() && want == rasterFingerprint(world.raster)) {
            zip.put("land_sea.png", carriedMask->second);
            wroteCarriedMask = true;
        } else if (!want.empty()) {
            report.info("od.land_sea",
                        "the province raster changed on the way through, so the land and sea "
                        "layer was redrawn from it rather than carried. Its coastline is now "
                        "province-accurate rather than pixel-accurate, which is the best a "
                        "changed map allows");
        }
    }
    if (!wroteCarriedMask) {
        zip.put("land_sea.png",
                encodePng(landSeaImage(raster, world.width, world.height, seaIds)));
    }

    Json meta = Json::object();
    meta["name"] = world.name;
    meta["description"] = world.description;
    meta["author"] = world.author;
    meta["map_date"] = formatOdDate(world.date);
    meta["license"] = world.license;
    meta["has_scripts"] = !world.scripts.empty();

    /* ---- the air layer ----
     *
     * Three things have to be true at once or Open Doctrines drops aircraft
     * on loading without a word, and all three are enforced here rather than
     * hoped for:
     *
     *   1. the province has an AIRFIELD. Aircraft in a province with an AA
     *      site, or with nothing, are refused outright (Game_Loading.cpp).
     *      Greater Diplomacy 5 has no airfield building, so one is derived.
     *   2. the field is big enough. A listing is clamped to the field's
     *      capacity, so a wing of forty on a level 1 field arrives as twelve.
     *   3. the country has the research. An aircraft is designed from parts
     *      on loading, and a country with no airframe designs nothing, so the
     *      whole wing is skipped.
     */
    Json airStructures = Json::object();
    Json airCraft = Json::object();
    Json airResearch = Json::object();
    long derivedFields = 0, raisedFields = 0, overflowed = 0, conflicted = 0;
    /* Which roles each nation has aircraft for, so that the research floor
     * below is the floor for what it actually flies and not for everything. */
    std::map<std::string, std::vector<AirGroup>> flownBy;

    for (const auto& p : world.provinces) {
        const std::string key = idKey(p.id);
        int planes = 0;
        Json wings = Json::array();
        for (const auto& g : p.aircraft) {
            if (!isAirRole(g.role) || g.count <= 0) continue;
            /* Clamped to what the largest field in the game can hold, because
             * the alternative is for Open Doctrines to do the clamping and
             * say nothing. */
            const int room = kAirfieldCapacity[kMaxAirStructureLevel] - planes;
            const int take = std::min(g.count, std::max(0, room));
            if (take < g.count) overflowed += g.count - take;
            if (take <= 0) continue;
            wings.push_back(Json{{"role", g.role}, {"n", take}});
            planes += take;
        }

        std::string kind = p.air_structure;
        int level = p.air_level;
        if (planes > 0) {
            if (kind == "aa") {
                /* A province holds one structure or the other, never both.
                 * The aircraft are the fact that would otherwise disappear
                 * entirely, so they win -- and the AA site is said out loud,
                 * not silently overwritten. */
                ++conflicted;
                kind.clear();
                level = 0;
            }
            const int needed = airfieldLevelFor(p.aircraft);
            if (kind.empty()) {
                kind = "airfield";
                level = needed;
                ++derivedFields;
            } else if (level < needed) {
                level = needed;
                ++raisedFields;
            }
        }
        if (!kind.empty() && level > 0) {
            airStructures[key] = Json{{"k", kind},
                                      {"l", std::min(level, kMaxAirStructureLevel)}};
        }
        if (!wings.empty()) {
            airCraft[key] = wings;
            auto& flown = flownBy[p.owner];
            for (const auto& g : p.aircraft) flown.push_back(g);
        }
    }

    long floored = 0;
    for (const auto& n : world.nations) {
        const auto idIt = isoToId.find(n.key);
        if (idIt == isoToId.end()) continue;
        std::vector<std::string> nodes;
        const auto od = n.extra.find("od");
        if (od != n.extra.end() && od->contains("research") && (*od)["research"].is_array()) {
            for (const auto& id : (*od)["research"]) {
                if (id.is_string() && isAirResearchNode(id.get<std::string>())) {
                    nodes.push_back(id.get<std::string>());
                }
            }
        }
        const auto gd5 = n.extra.find("gd5");
        if (gd5 != n.extra.end() && gd5->contains("research") && (*gd5)["research"].is_object()) {
            for (const auto& id : airNodesFromGd5((*gd5)["research"])) nodes.push_back(id);
        }
        /* The floor, for a nation that has aircraft and nothing that lets it
         * build one. Greater Diplomacy 5 will happily hand you a map like
         * that -- aircraft are units and the research is a separate table
         * nobody has to fill in -- and without this the aeroplanes are
         * written, loaded, and discarded by the design step in silence. */
        const auto flown = flownBy.find(n.key);
        if (flown != flownBy.end() && nodes.empty()) {
            nodes = airNodesToFly(flown->second);
            if (!nodes.empty()) ++floored;
        }
        std::sort(nodes.begin(), nodes.end());
        nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
        if (!nodes.empty()) airResearch[std::to_string(idIt->second)] = nodes;
    }

    if (!airStructures.empty() || !airCraft.empty() || !airResearch.empty()) {
        Json airDoc = Json::object();
        airDoc["version"] = 1;
        airDoc["structures"] = airStructures;
        airDoc["aircraft"] = airCraft;
        airDoc["research"] = airResearch;
        zip.putText("air.json", airDoc.dump());
    }

    zip.putText("metadata.json", meta.dump());
    zip.putText("provinces.json", provinces.dump());
    zip.putText("countries.json", countries.dump());
    zip.putText("population.json", population.dump());
    zip.putText("resources.json", resources.dump());
    zip.putText("ports.json", ports.dump());
    zip.putText("armies.json", armies.dump());
    zip.putText("ships.json", ships.dump());
    zip.putText("relations.json", relations.dump());
    zip.putText("claims.json", claims.dump());
    zip.putText("political_compass.json", compass.dump());
    zip.putText("country_compass.json", countryCompass.dump());
    zip.putText("minorities.json", minorities.dump());
    if (!researchNodes.empty()) {
        zip.putText("research.json", researchNodes.dump());
        report.info("od.research",
                    "wrote research.json for " + std::to_string(researchNodes.size())
                        + " nation(s). Open Doctrines does not read this file yet -- see "
                          "docs/research.md for the fifteen lines in Game_Loading.cpp that "
                          "would make it take effect.");
    }
    if (!startingPolicies.empty()) {
        zip.putText("starting_policies.json", Json{{"starting_policies", startingPolicies}}.dump());
    }

    for (const auto& s : world.scripts) {
        zip.putText("scripts/" + s.name, s.text);
    }

    /* Files the model never modelled, put back exactly as they were read --
     * policies.json, the flag licences, the symbol set, the thumbnail. */
    if (sidecarOd != world.sidecar.end()) {
        const auto files = sidecarOd->find("files");
        if (files != sidecarOd->end() && files->is_object()) {
            for (auto it = files->begin(); it != files->end(); ++it) {
                if (!zip.has(it.key())) zip.putText(it.key(), it.value().dump());
            }
        }
    }
    for (const auto& kv : world.sidecar_blobs) {
        if (!startsWith(kv.first, "od/")) continue;
        const std::string name = kv.first.substr(3);
        if (!zip.has(name)) zip.put(name, kv.second);
    }

    if (opt.carry_sidecar) writeSidecarInto(zip, world, extraBlobs);

    /* Restore the member order the archive had, so that two versions of a map
     * diff on content rather than on layout. */
    if (sidecarOd != world.sidecar.end() && sidecarOd->contains("zip_order")) {
        std::vector<ZipEntry> ordered;
        std::vector<bool> used(zip.entries.size(), false);
        for (const auto& want : (*sidecarOd)["zip_order"]) {
            const std::string name = want.value("name", std::string());
            for (size_t i = 0; i < zip.entries.size(); ++i) {
                if (used[i] || zip.entries[i].name != name) continue;
                zip.entries[i].mtime = want.value("mtime", int64_t(0));
                ordered.push_back(zip.entries[i]);
                used[i] = true;
                break;
            }
            if (want.value("dir", false)) {
                bool present = false;
                for (const auto& o : ordered) present = present || (o.name == name && o.is_dir);
                if (!present) {
                    ZipEntry d;
                    d.name = name;
                    d.is_dir = true;
                    d.mtime = want.value("mtime", int64_t(0));
                    ordered.push_back(d);
                }
            }
        }
        for (size_t i = 0; i < zip.entries.size(); ++i) {
            if (!used[i]) ordered.push_back(zip.entries[i]);
        }
        zip.entries = std::move(ordered);
    }

    std::string err;
    if (!writeZip(path, zip, err)) {
        setLastError(err);
        return false;
    }

    /* GD5's `materials` and Open Doctrines' `treasury` are both "what this
     * country has to spend", and they are not the same number. GD5 scenarios
     * start their nations at zero and let them accumulate -- its 1914 scenario
     * gives 765 of 766 nations nothing at all -- while Open Doctrines expects
     * a starting endowment and its shipped 1914 map hands out a median of 10.
     * Translated faithfully, that zero is still zero, and the first simulated
     * turn bankrupts the entire world. Saying so is the honest thing; picking
     * a number out of the air and calling it a translation is not. */
    /* The mirror of the note the GD5 writer makes. GD5's five domestic policy
     * cards are not any of Open Doctrines' fifty-nine doctrines -- different
     * names, different requirements, different effects -- so they are carried
     * rather than guessed at, and a player is told so once. */
    long withPolicies = 0;
    for (const auto& n : world.nations) {
        const auto gd5 = n.extra.find("gd5");
        if (gd5 != n.extra.end() && gd5->is_object() && gd5->contains("domestic_policies")
            && (*gd5)["domestic_policies"].is_object()
            && !(*gd5)["domestic_policies"].empty()) {
            ++withPolicies;
        }
    }
    if (withPolicies > 0) {
        report.warn("od.policies",
                    std::to_string(withPolicies) +
                        " nation(s) have GD5 domestic policies, which are a different set from "
                        "Open Doctrines' doctrines and are not written as them. They are carried "
                        "in the sidecar and return intact; the political axis both are gated on "
                        "does cross");
    }

    long funded = 0;
    for (const auto& n : world.nations) {
        if (n.treasury > 0.0) ++funded;
    }
    if (!world.nations.empty() && funded * 20 < static_cast<long>(world.nations.size())) {
        report.warn("od.treasury",
                    "almost no nation on this map has a treasury (" + std::to_string(funded)
                        + " of " + std::to_string(world.nations.size())
                        + "). GD5 starts its nations with an empty stockpile and Open Doctrines "
                          "expects a starting endowment, so the map will load and play but every "
                          "country goes bankrupt on the first turn. Set starting treasuries in "
                          "Open Doctrines' map editor, or in countries.json.");
    }

    if (derivedFields > 0) {
        report.info("od.airfield_derived",
                    "derived " + std::to_string(derivedFields) +
                        " airfield(s) for provinces that hold aircraft and had no air structure. "
                        "Open Doctrines refuses aircraft at a province without an airfield, and "
                        "Greater Diplomacy 5 has no airfield building to translate, so the level "
                        "is the smallest that holds the wing and flies its class.");
    }
    if (floored > 0) {
        report.info("od.air_research_floor",
                    "granted " + std::to_string(floored) +
                        " nation(s) the least air research their aircraft need to exist. Open "
                        "Doctrines designs an aeroplane from researched parts when it loads a map "
                        "and skips a wing it cannot design, so aircraft without research are "
                        "aircraft that quietly do not arrive.");
    }
    if (raisedFields > 0) {
        report.info("od.airfield_raised",
                    "raised " + std::to_string(raisedFields) +
                        " airfield(s) to a level that holds the aircraft listed at them");
    }
    if (conflicted > 0) {
        report.warn("od.air_conflict",
                    std::to_string(conflicted) +
                        " province(s) had both aircraft and an AA site, which Open Doctrines does "
                        "not allow -- one air structure per province. The airfield was written and "
                        "the AA site dropped; it returns from the sidecar on the way back.");
    }
    if (overflowed > 0) {
        report.warn("od.air_overflow",
                    std::to_string(overflowed) +
                        " aircraft did not fit: a level 3 airfield, the largest there is, holds "
                        + std::to_string(kAirfieldCapacity[kMaxAirStructureLevel])
                        + ". They are carried and return on the way back.");
    }

    /* Fog of war is a GD5 SCENARIO SETTING and an Open Doctrines WORLD
     * SETTING, which sounds like the same thing and is not. GD5 stores
     * `fog_of_war` in meta.json, so the map carries it; Open Doctrines reads
     * fog from no map file at all -- it is a switch in the world browser,
     * default off -- so there is nowhere to write it to. Saying so once is the
     * whole of what can be done about it. */
    {
        const auto gd5 = world.sidecar.find("gd5");
        if (gd5 != world.sidecar.end() && gd5->is_object() && gd5->contains("meta")
            && (*gd5)["meta"].is_object() && (*gd5)["meta"].contains("scenario_settings")
            && (*gd5)["meta"]["scenario_settings"].is_object()
            && (*gd5)["meta"]["scenario_settings"].value("fog_of_war", false)) {
            report.info("od.fog_of_war",
                        "this scenario asks for fog of war, which a .odmap cannot declare: Open "
                        "Doctrines takes it from the world browser instead. Turn on Experimental "
                        "-> \"Fog of War worlds\", then switch fog on in the map's \"i\" popup.");
        }
    }

    report.info("od.write", "wrote " + std::to_string(world.provinces.size()) + " provinces to "
                                + path);
    if (opt.strict && report.hasWarnings()) {
        setLastError("strict mode: the translation produced warnings");
        return false;
    }
    return true;
}

}  // namespace dragoman
