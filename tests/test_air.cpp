/* The air layer, which crosses for the first time.
 *
 * Both games grew an air force in October 2026 without either knowing, and
 * they meet at one fact: how many aircraft are at a place and what they are
 * for. These check that the fact survives both directions, that the three
 * conditions Open Doctrines silently enforces are met by what is written, and
 * that the two roles GD5 cannot fly are carried rather than turned into the
 * nearest aircraft it can.
 */
#include <dragoman/dragoman.h>

#include <algorithm>
#include <filesystem>
#include <string>

#include "Check.h"
#include "Fixture.h"
#include "Formats.h"

using namespace dragoman;
namespace fs = std::filesystem;

static int aircraftOfRole(const World& w, int64_t provinceId, const std::string& role) {
    const Province* p = w.findProvince(provinceId);
    if (!p) return -1;
    int n = 0;
    for (const auto& g : p->aircraft) {
        if (g.role == role) n += g.count;
    }
    return n;
}

/* Counts aircraft in a written GD5 map the way GD5 itself would: units of a
 * type its unit table calls an aeroplane. A separate implementation from the
 * library's on purpose, so a bug there does not agree with itself here. */
static int aircraftInWrittenGd5(const std::string& dir, int64_t provinceId) {
    Options opt;
    /* Without the record. The sidecar's whole job is to put back what GD5
     * could not hold, and reading it here would count aircraft GD5 never saw
     * -- which is the opposite of what this helper is for. */
    opt.carry_sidecar = false;
    Report report;
    World read;
    if (!readGd5Map(dir, opt, read, report)) return -1;
    const Province* p = read.findProvince(provinceId);
    if (!p) return -1;
    int n = 0;
    for (const auto& g : p->aircraft) n += g.count;
    return n;
}

static World worldWithAircraft() {
    World w = fixture::makeWorld();
    /* 1944, so that GD5 has a bomber to fly. Before 1935 it has none, and the
     * fixture's own 1914 is used below to check exactly that. */
    w.date.year = 1944;
    Province* p = w.findProvince(2);
    AirGroup fighters;
    fighters.role = "intercept";
    fighters.count = 8;
    p->aircraft.push_back(fighters);
    AirGroup bombers;
    bombers.role = "bombing";
    bombers.count = 4;
    p->aircraft.push_back(bombers);
    return w;
}

/* An airfield is REQUIRED, not optional: Open Doctrines refuses aircraft at a
 * province that has none, so a map written without one loses every aeroplane
 * on it without a word. Nothing in the model says a .odmap must carry one, so
 * this is the check that the writer supplies it. */
static void testAircraftAlwaysGetAnAirfield() {
    Options opt;
    Report report;
    World w = worldWithAircraft();
    CHECK(!w.findProvince(2)->has_air_structure);

    const std::string odmap = fixture::scratch("air-derived.odmap");
    REQUIRE(writeOdMap(odmap, w, opt, report));

    World back;
    Report r2;
    REQUIRE(readOdMap(odmap, opt, back, r2));
    const Province* p = back.findProvince(2);
    REQUIRE(p != nullptr);
    CHECK_EQ(p->air_structure, std::string("airfield"));
    CHECK(p->air_level >= 1);
    CHECK_EQ(aircraftOfRole(back, 2, "intercept"), 8);
    CHECK_EQ(aircraftOfRole(back, 2, "bombing"), 4);
}

/* The field has to be big enough for the wing AND high enough for its class:
 * a level 1 field holds twelve aircraft and flies neither fighters nor
 * bombers, so writing one under a bomber wing produces a map that contradicts
 * the game it is for. */
static void testTheAirfieldFitsTheWing() {
    CHECK_EQ(airfieldLevelFor({}), 0);

    std::vector<AirGroup> transports{{"paradrop", 4}};
    CHECK_EQ(airfieldLevelFor(transports), 1);

    std::vector<AirGroup> fighters{{"intercept", 4}};
    CHECK_EQ(airfieldLevelFor(fighters), 2);

    std::vector<AirGroup> bombers{{"bombing", 1}};
    CHECK_EQ(airfieldLevelFor(bombers), 3);

    /* Capacity can demand more than the class does. */
    std::vector<AirGroup> manyTransports{{"paradrop", 40}};
    CHECK_EQ(airfieldLevelFor(manyTransports), 3);
    std::vector<AirGroup> someTransports{{"paradrop", 20}};
    CHECK_EQ(airfieldLevelFor(someTransports), 2);
}

/* GD5 has no transport aeroplane and its naval combat does not admit aircraft,
 * so the nearest translation of a paradrop or anti-ship wing is a bomber --
 * and a bomber is what would come home, because the bombing role claims that
 * aircraft first. The library refuses the substitution; this is the check that
 * it keeps refusing it. */
static void testRolesGd5CannotFlyAreNotSubstituted() {
    CHECK_EQ(gd5UnitForRole("paradrop", 1944), std::string());
    CHECK_EQ(gd5UnitForRole("ship_strike", 1944), std::string());
    /* An escort is a fighter and GD5 has one fighter per era, which the
     * interceptor already is. Sharing it would make the return trip guess. */
    CHECK_EQ(gd5UnitForRole("escort", 1944), std::string());
    CHECK_EQ(gd5UnitForRole("intercept", 1944), std::string("Piston Fighter"));
    CHECK_EQ(gd5UnitForRole("intercept", 1914), std::string("Biplane"));
    CHECK_EQ(gd5UnitForRole("intercept", 1955), std::string("Jet Fighter"));
    CHECK_EQ(gd5UnitForRole("bombing", 1944), std::string("Piston Bomber"));
    /* GD5 has no bomber at all before the Piston Bomber of 1935. */
    CHECK_EQ(gd5UnitForRole("bombing", 1914), std::string());

    /* And GD5's own two that have no role here. */
    CHECK(isGd5AirUnit("V2 Rocket"));
    CHECK_EQ(roleForGd5Unit("V2 Rocket"), std::string());
    CHECK_EQ(roleForGd5Unit("Piston Bomber"), std::string("bombing"));
    CHECK_EQ(roleForGd5Unit("Infantry Type 1914"), std::string());
    CHECK(!isGd5AirUnit("Infantry Type 1914"));
}

/* A wing GD5 can fly crosses as units and comes home; a wing it cannot is
 * carried and comes home too, and neither turns into the other. */
static void testAWingSurvivesTheRoundTrip() {
    Options opt;
    Report report;
    World w = worldWithAircraft();
    AirGroup paratroops;
    paratroops.role = "paradrop";
    paratroops.count = 6;
    w.findProvince(2)->aircraft.push_back(paratroops);
    AirGroup torpedoes;
    torpedoes.role = "ship_strike";
    torpedoes.count = 3;
    w.findProvince(2)->aircraft.push_back(torpedoes);

    const std::string gd5 = fixture::scratch("air-roundtrip-gd5");
    fs::remove_all(gd5);
    REQUIRE(writeGd5Map(gd5, w, opt, report));

    /* The twelve GD5 can fly are units on the map; the nine it cannot are not
     * there at all, rather than being nine more bombers. */
    CHECK_EQ(aircraftInWrittenGd5(gd5, 2), 12);

    World crossing;
    Report r2;
    REQUIRE(readGd5Map(gd5, opt, crossing, r2));
    const std::string odmap = fixture::scratch("air-roundtrip.odmap");
    REQUIRE(writeOdMap(odmap, crossing, opt, r2));

    World home;
    Report r3;
    REQUIRE(readOdMap(odmap, opt, home, r3));
    CHECK_EQ(aircraftOfRole(home, 2, "intercept"), 8);
    CHECK_EQ(aircraftOfRole(home, 2, "bombing"), 4);
    CHECK_EQ(aircraftOfRole(home, 2, "paradrop"), 6);
    CHECK_EQ(aircraftOfRole(home, 2, "ship_strike"), 3);
}

/* The aerospace technologies are flags in a chain, not a ladder, which is why
 * they are not among Research.cpp's. A country holding a late one must come
 * out holding the ones beneath it, or GD5 is handed a tree it would refuse. */
static void testTheAerospaceChainClosesOverItsRequirements() {
    const Json none = airResearchGd5FromNodes({});
    CHECK(none.empty());

    /* A jet fighter implies every aerospace technology before it. */
    const Json jet = airResearchGd5FromNodes({"ap_fighter3"});
    CHECK(jet.contains("jet_fighter"));
    CHECK(jet.contains("jet_engine"));
    CHECK(jet.contains("piston_bomber"));
    CHECK(jet.contains("piston_fighter"));
    CHECK(jet.contains("biplane"));

    /* And nothing on a branch it does not reach. */
    const Json early = airResearchGd5FromNodes({"air1"});
    CHECK(early.contains("biplane"));
    CHECK(!early.contains("jet_fighter"));
    CHECK(!early.contains("v2_rocket"));
}

/* Coming the other way, a GD5 flag has to grant enough for Open Doctrines to
 * DESIGN an aeroplane. An airframe alone designs nothing -- the game needs a
 * body, an engine, a fuel tank and something to shoot with, or it drops the
 * whole wing on loading without a word. */
static void testAerospaceFlagsGrantEnoughToFly() {
    Json research = Json::object();
    research["biplane"] = 1;
    const std::vector<std::string> nodes = airNodesFromGd5(research);
    const auto has = [&nodes](const char* id) {
        return std::find(nodes.begin(), nodes.end(), id) != nodes.end();
    };
    CHECK(has("air1"));         /* the airfield itself */
    CHECK(has("ap_trainer"));   /* a body */
    CHECK(has("ap_engine1"));   /* an engine */
    CHECK(has("ap_tank1"));     /* a fuel tank: every tank is gated */
    CHECK(has("ap_gun1"));      /* something to shoot with */

    /* A country with no aerospace technology at all gets no air research,
     * rather than the first rung of it. */
    CHECK(airNodesFromGd5(Json::object()).empty());

    /* And the node test that decides which research goes in air.json. */
    CHECK(isAirResearchNode("air2"));
    CHECK(isAirResearchNode("aa3"));
    CHECK(isAirResearchNode("ap_rack4"));
    CHECK(!isAirResearchNode("ind4"));
    CHECK(!isAirResearchNode("navy1"));
    CHECK(!isAirResearchNode("airborne_assault"));
}

/* An AA site has no GD5 counterpart of any kind, so it can only come home from
 * the record -- and it must, or a map loses its air defence by visiting. */
static void testAnAaSiteComesHome() {
    Options opt;
    Report report;
    World w = fixture::makeWorld();
    Province* p = w.findProvince(3);
    p->air_structure = "aa";
    p->air_level = 2;
    p->has_air_structure = true;

    const std::string gd5 = fixture::scratch("air-aa-gd5");
    fs::remove_all(gd5);
    REQUIRE(writeGd5Map(gd5, w, opt, report));

    World crossing;
    Report r2;
    REQUIRE(readGd5Map(gd5, opt, crossing, r2));
    const std::string odmap = fixture::scratch("air-aa.odmap");
    REQUIRE(writeOdMap(odmap, crossing, opt, r2));

    World home;
    Report r3;
    REQUIRE(readOdMap(odmap, opt, home, r3));
    const Province* back = home.findProvince(3);
    REQUIRE(back != nullptr);
    CHECK_EQ(back->air_structure, std::string("aa"));
    CHECK_EQ(back->air_level, 2);
}

/* The research floor, as a property rather than five literals.
 *
 * Open Doctrines designs an aeroplane from parts when it loads a map, and the
 * design needs a body, an ENGINE, a fuel tank and ordnance that counts toward
 * the role. Every engine and every tank in the game is gated behind research
 * -- there is no free engine the way there is a free "no armour" -- so a floor
 * missing either grants a country the right to own aeroplanes it cannot
 * build, and the whole wing is dropped on loading without a word. That is not
 * hypothetical: the first version of the table had no engine on any row, and
 * a GD5 map with 3,234 aircraft loaded 0 of them. */
static void testEveryRolesFloorCanActuallyBeBuilt() {
    for (int i = 0; kAirRoles[i]; ++i) {
        const std::string role = kAirRoles[i];
        std::vector<AirGroup> wing{{role, 1}};
        const std::vector<std::string> nodes = airNodesToFly(wing);
        const auto hasPrefix = [&nodes](const char* prefix) {
            for (const auto& n : nodes) {
                if (n.rfind(prefix, 0) == 0) return true;
            }
            return false;
        };
        if (nodes.empty()) {
            check::report(__FILE__, __LINE__, "airNodesToFly(" + role + ")",
                          "no floor at all for a role the game has");
            continue;
        }
        if (!hasPrefix("ap_engine")) {
            check::report(__FILE__, __LINE__, role + " floor", "names no engine");
        }
        if (!hasPrefix("ap_tank")) {
            check::report(__FILE__, __LINE__, role + " floor", "names no fuel tank");
        }
        /* A body: one of the airframes, which are the ap_ nodes that are
         * neither engine, tank, armour, gun nor rack. */
        bool body = false;
        for (const auto& n : nodes) {
            if (n == "ap_trainer" || n.rfind("ap_fighter", 0) == 0
                || n.rfind("ap_bomber", 0) == 0 || n.rfind("ap_transport", 0) == 0) {
                body = true;
            }
        }
        if (!body) check::report(__FILE__, __LINE__, role + " floor", "names no airframe");
        /* And an airfield to fly it from, since aircraft at a province
         * without one are refused outright. */
        if (!hasPrefix("air")) {
            check::report(__FILE__, __LINE__, role + " floor", "names no airfield");
        }
    }
}

/* The wings come home in a fixed order, whatever path each one took.
 *
 * The round-trip check compares lists by position, and a province whose
 * fighters crossed as units while its paratroops were carried in the sidecar
 * has its wings assembled from two sources. Appending the carried ones put
 * them last rather than in order, which the check read as a role that had
 * changed when every aircraft was exactly where it started. */
static void testWingsComeHomeInAFixedOrder() {
    Options opt;
    Report report;
    World w = worldWithAircraft();   /* intercept, then bombing */
    AirGroup paratroops;
    paratroops.role = "paradrop";    /* carried: sorts last */
    paratroops.count = 6;
    w.findProvince(2)->aircraft.push_back(paratroops);
    AirGroup escorts;
    escorts.role = "escort";         /* carried: sorts second */
    escorts.count = 5;
    w.findProvince(2)->aircraft.push_back(escorts);

    const std::string gd5 = fixture::scratch("air-order-gd5");
    fs::remove_all(gd5);
    REQUIRE(writeGd5Map(gd5, w, opt, report));
    World crossing;
    Report r2;
    REQUIRE(readGd5Map(gd5, opt, crossing, r2));

    const Province* p = crossing.findProvince(2);
    REQUIRE(p != nullptr);
    CHECK_EQ(p->aircraft.size(), size_t(4));
    /* Alphabetical by role, which is an order both readers can produce
     * without consulting each other. */
    for (size_t i = 1; i < p->aircraft.size(); ++i) {
        if (!(p->aircraft[i - 1].role < p->aircraft[i].role)) {
            check::report(__FILE__, __LINE__, "wing order",
                          p->aircraft[i - 1].role + " before " + p->aircraft[i].role);
        }
    }
    CHECK_EQ(aircraftOfRole(crossing, 2, "escort"), 5);
    CHECK_EQ(aircraftOfRole(crossing, 2, "paradrop"), 6);
}

/* Air research is MERGED into what a nation already holds, never appended.
 *
 * A .odmap written by this library names a nation's air technologies in
 * air.json and in its carried research both, so a reader that appends grows
 * the list by its own length on every visit -- eight nodes to sixteen to
 * thirty-two -- and the round trip fails on a length nobody changed. */
static void testAirResearchDoesNotDoubleOnEveryVisit() {
    Options opt;
    Report report;
    World w = worldWithAircraft();
    Nation* ger = w.findNation("GER");
    REQUIRE(ger != nullptr);
    ger->extra["od"]["research"] = Json::array({"air1", "air2", "ap_fighter1",
                                                "ap_engine1", "ap_tank1", "ap_gun1"});
    const size_t before = ger->extra["od"]["research"].size();

    std::string path = fixture::scratch("air-research-0.odmap");
    REQUIRE(writeOdMap(path, w, opt, report));

    /* Twice, because once would not show a list that doubles. */
    for (int visit = 1; visit <= 2; ++visit) {
        World back;
        Report r;
        REQUIRE(readOdMap(path, opt, back, r));
        const Nation* n = back.findNation("GER");
        REQUIRE(n != nullptr);
        const Json& held = n->extra["od"]["research"];
        CHECK_EQ(held.size(), before);
        /* And no node named twice within one list. */
        for (size_t i = 0; i < held.size(); ++i) {
            for (size_t j = i + 1; j < held.size(); ++j) {
                if (held[i] == held[j]) {
                    check::report(__FILE__, __LINE__, "air research",
                                  "names " + held[i].get<std::string>() + " twice");
                }
            }
        }
        path = fixture::scratch("air-research-" + std::to_string(visit) + ".odmap");
        Report w2;
        REQUIRE(writeOdMap(path, back, opt, w2));
    }
}

int main() {
    testAircraftAlwaysGetAnAirfield();
    testTheAirfieldFitsTheWing();
    testRolesGd5CannotFlyAreNotSubstituted();
    testAWingSurvivesTheRoundTrip();
    testTheAerospaceChainClosesOverItsRequirements();
    testAerospaceFlagsGrantEnoughToFly();
    testEveryRolesFloorCanActuallyBeBuilt();
    testWingsComeHomeInAFixedOrder();
    testAirResearchDoesNotDoubleOnEveryVisit();
    testAnAaSiteComesHome();
    return check::finish("test_air");
}
