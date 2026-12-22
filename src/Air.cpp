/* The air layer, between five roles and six aeroplanes.
 *
 * Both games grew an air force in October 2026, within a month of each other
 * and without either knowing: Greater Diplomacy 5 added air mechanics and an
 * aerospace research tree, Open Doctrines added airfields, AA sites, aircraft
 * designed from parts, and five missions to fly. They meet at the only fact
 * both state plainly -- how many aircraft are at a place, and what they are
 * for -- and everything else about the two systems is different.
 *
 * ONE TABLE, READ BOTH WAYS. The pairing between a role and a GD5 aircraft is
 * written once and asked in both directions, for the reason Unciv's own
 * importer records about terrain: two `if` chains facing each other had
 * already drifted there, and a quarter of a map changed in silence. A table
 * that is one table cannot drift.
 *
 * What does NOT pair, and is said out loud instead of fudged:
 *
 *   - `paradrop`. GD5 has no transport aircraft and no airborne assault.
 *   - `ship_strike`. GD5's naval combat does not admit aircraft; the nearest
 *     thing it has is a bomber, which is what the role becomes, so the fact
 *     that it was anti-ship survives only in the record.
 *   - V1 and V2. GD5 calls them aircraft with an `air_role` of "strike" and
 *     they are cruise and ballistic missiles. Open Doctrines delivers that
 *     kind of ordnance from an artillery order, not from an airfield, so
 *     there is no role to put them in and they are carried.
 *   - AA sites. GD5 has no anti-aircraft building of any kind.
 */
#include "Formats.h"

#include <algorithm>

namespace dragoman {

namespace {

/* An Open Doctrines role, the GD5 aircraft that stands for it, and from which
 * year that aircraft is the one to use. GD5 names a unit for its generation
 * the way it names "Infantry Type 1914", so which fighter a map gets depends
 * on the map's date and not on a preference of ours.
 *
 * Ordered newest first within a role, so the first row whose year has come is
 * the right one. */
struct AirPairing {
    const char* role;
    const char* unit;
    int         from_year;
};

const AirPairing kPairings[] = {
    {"intercept",   "Jet Fighter",    1950},
    {"intercept",   "Piston Fighter", 1930},
    {"intercept",   "Biplane",           0},
    {"bombing",     "Piston Bomber",  1935},
};

/* NO TWO ROLES SHARE AN AIRCRAFT, and the table is short because of it.
 *
 * `escort`, `ship_strike` and `paradrop` are all absent, and a bomber wing
 * before 1935 is absent too. GD5 has no transport aeroplane, its naval combat
 * does not admit aircraft, it has no bomber at all until the Piston Bomber,
 * and its three fighters are three GENERATIONS rather than three roles -- in
 * any one year there is exactly one fighter to be had.
 *
 * So the nearest translation of each of them is an aircraft another role has
 * a better claim to, and a map that crossed and came back would have
 * interceptors where it had escorts and strategic bombers where it had
 * torpedo wings. Letting two roles share one aircraft makes the return trip
 * guess which was which, and a guess here is indistinguishable from a
 * mistranslation. Borrowing the wrong aircraft is the same error as borrowing
 * Dyes for rubber on the Unciv path and is refused for the same reason: these
 * wings are carried, reported, and returned exactly as they left. */

/* Which role a GD5 aircraft comes home as. Listed separately from the table
 * above rather than derived from it, because the two directions genuinely are
 * not inverses: three fighters all mean `intercept`, and two of GD5's six
 * aircraft mean no role at all. */
struct UnitHoming {
    const char* unit;
    const char* role;   /* empty: no Open Doctrines role exists for it */
};

const UnitHoming kHoming[] = {
    {"Biplane",        "intercept"},
    {"Piston Fighter", "intercept"},
    {"Jet Fighter",    "intercept"},
    {"Piston Bomber",  "bombing"},
    {"V1 Flying Bomb", ""},
    {"V2 Rocket",      ""},
};

/* One GD5 aerospace technology and the Open Doctrines nodes it implies.
 *
 * These are FLAGS, not a ladder, which is why they are not in Research.cpp's
 * `kLadders`: every aerospace technology has a ceiling of 1, and that file
 * refuses -- rightly -- to read a flag as a position on a scale. A chain of
 * flags is its own shape and gets its own table.
 *
 * The nodes named are the DEEPEST ones, not the whole set. Open Doctrines'
 * `grantResearch` walks a node's dependencies recursively, so naming
 * `ap_fighter3` grants the two airframes and two engines beneath it as well.
 * Naming the closure here instead would be a second copy of Open Doctrines'
 * own tree, which is exactly the thing that goes stale.
 *
 * Each row names enough to FLY. An airframe alone designs nothing: Open
 * Doctrines' `autoDesign` needs a body, an engine, a fuel tank and -- for a
 * fighter -- something to shoot with, or it returns false and the aircraft are
 * dropped on loading without a word. The first row therefore carries the fuel
 * tank and the machine gun that every later row relies on. */
struct AeroStep {
    const char* tech;
    const char* nodes[6];   /* nullptr-terminated */
};

const AeroStep kAeroChain[] = {
    {"biplane",        {"air1", "ap_trainer", "ap_engine1", "ap_tank1", "ap_gun1", nullptr}},
    {"piston_fighter", {"air2", "ap_fighter1", "ap_engine2", nullptr}},
    {"piston_bomber",  {"air3", "ap_bomber1", "ap_engine3", "ap_rack1", nullptr}},
    {"v1_flying_bomb", {"ap_rack2", nullptr}},
    {"v2_rocket",      {"ap_rack3", nullptr}},
    {"jet_engine",     {"ap_engine4", nullptr}},
    {"jet_fighter",    {"ap_fighter3", "ap_gun3", nullptr}},
};

/* GD5's aerospace technologies require each other in a chain, so a map that
 * names a late one and not the ones beneath it describes a tree GD5 would
 * refuse. These are the requirements, read straight off
 * `data/json/research_template.json`. */
struct AeroRequires {
    const char* tech;
    const char* needs;   /* empty: a root */
};

const AeroRequires kAeroRequires[] = {
    {"biplane",        ""},
    {"piston_fighter", "biplane"},
    {"piston_bomber",  "piston_fighter"},
    {"v1_flying_bomb", "piston_bomber"},
    {"v2_rocket",      "v1_flying_bomb"},
    {"jet_engine",     "piston_bomber"},
    {"jet_fighter",    "jet_engine"},
};

/* The least a country must have researched for Open Doctrines to be able to
 * DESIGN an aeroplane of a role, and therefore for the aircraft listed at its
 * airfields to exist at all.
 *
 * This is not a nicety. `autoDesign` assembles an aircraft from parts on
 * loading and needs a body that fits the role, an engine, a fuel tank -- every
 * tank in the game is gated, there is no free one -- and ordnance that counts
 * toward the role, or it returns false and the entire wing is skipped in
 * silence. A GD5 map that has aircraft and no aerospace research, which is a
 * map GD5 itself will happily hand you, therefore converts to a .odmap whose
 * every aeroplane disappears on load. Measured: 3,234 aircraft written, 0
 * loaded. Naming the deepest node is enough -- Open Doctrines walks the
 * dependencies itself. */
struct RoleFloor {
    const char* role;
    const char* nodes[6];   /* nullptr-terminated */
};

/* EVERY ROW CARRIES AN ENGINE AND A TANK, and the first version of this table
 * carried neither consistently. An airframe, a gun and a fuel tank designed
 * nothing, because `autoDesign` needs an engine as well and every engine in
 * the game is gated behind `ap_engine1` -- there is no free one, the way
 * `arm_none` is a free armour. Measured on a GD5 map with 3,234 aircraft and
 * no aerospace research: 87 nations granted the research, 609 grants made,
 * 0 aircraft loaded. The parts a design needs are a body, an engine, a tank
 * and ordnance that counts toward the role, and a row short of any one of them
 * is a row that grants nothing at all. */
const RoleFloor kRoleFloors[] = {
    {"intercept",   {"air2", "ap_fighter1", "ap_gun1", "ap_engine1", "ap_tank1", nullptr}},
    {"escort",      {"air2", "ap_fighter1", "ap_gun1", "ap_engine1", "ap_tank1", nullptr}},
    {"bombing",     {"air3", "ap_bomber1", "ap_rack1", "ap_engine1", "ap_tank1", nullptr}},
    /* An anti-ship wing wants a torpedo; a bomb rack counts toward the role
     * too, but the torpedo is the part the role is named for. */
    {"ship_strike", {"air3", "ap_bomber1", "ap_rack4", "ap_engine1", "ap_tank1", nullptr}},
    {"paradrop",    {"air1", "ap_transport1", "ap_engine1", "ap_tank1", nullptr}},
};

bool holdsTech(const Json& research, const char* tech) {
    if (!research.is_object() || !research.contains(tech)) return false;
    const Json& v = research[tech];
    return v.is_number() && v.get<double>() > 0.0;
}

}  // namespace

const char* const kAirRoles[] = {"intercept", "escort", "bombing", "ship_strike", "paradrop",
                                 nullptr};

bool isAirRole(const std::string& role) {
    for (int i = 0; kAirRoles[i]; ++i) {
        if (role == kAirRoles[i]) return true;
    }
    return false;
}

std::string gd5UnitForRole(const std::string& role, int year) {
    for (const auto& pair : kPairings) {
        if (role == pair.role && year >= pair.from_year) return pair.unit;
    }
    return std::string();
}

bool isGd5AirUnit(const std::string& unit_type) {
    for (const auto& h : kHoming) {
        if (unit_type == h.unit) return true;
    }
    return false;
}

std::string roleForGd5Unit(const std::string& unit_type) {
    for (const auto& h : kHoming) {
        if (unit_type == h.unit) return h.role;
    }
    return std::string();
}

/* An air research node is one Open Doctrines' air tree owns: the airfield and
 * AA ladders, and every aircraft part. The prefixes are the tree's own, from
 * Game_Research.cpp, and the test is spelled out rather than matched so that a
 * node named `airborne_something` one day does not quietly join the set. */
bool isAirResearchNode(const std::string& id) {
    if (startsWith(id, "ap_")) return true;
    for (const char* n : {"air1", "air2", "air3", "aa1", "aa2", "aa3"}) {
        if (id == n) return true;
    }
    return false;
}

std::vector<std::string> airNodesFromGd5(const Json& research) {
    std::vector<std::string> nodes;
    if (!research.is_object() || research.empty()) return nodes;
    for (const auto& step : kAeroChain) {
        if (!holdsTech(research, step.tech)) continue;
        for (int i = 0; step.nodes[i]; ++i) nodes.push_back(step.nodes[i]);
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return nodes;
}

Json airResearchGd5FromNodes(const std::vector<std::string>& nodes) {
    Json research = Json::object();
    if (nodes.empty()) return research;

    const auto has = [&nodes](const char* id) {
        return std::find(nodes.begin(), nodes.end(), id) != nodes.end();
    };

    /* A technology is set when the deepest node its row names is held. The
     * row's first node is the deepest: `ap_fighter3` for the jet fighter,
     * `air1` for the biplane. The others on the row ride along with it in
     * Open Doctrines and say nothing of their own here. */
    std::vector<std::string> held;
    for (const auto& step : kAeroChain) {
        if (step.nodes[0] && has(step.nodes[0])) held.push_back(step.tech);
    }
    if (held.empty()) return research;

    /* Close the set under GD5's own requirements, so the map describes a tree
     * GD5 would accept rather than a jet fighter with no engine behind it. */
    bool grew = true;
    while (grew) {
        grew = false;
        for (const auto& req : kAeroRequires) {
            if (!*req.needs) continue;
            const bool holdsIt =
                std::find(held.begin(), held.end(), req.tech) != held.end();
            const bool holdsNeed =
                std::find(held.begin(), held.end(), req.needs) != held.end();
            if (holdsIt && !holdsNeed) {
                held.push_back(req.needs);
                grew = true;
            }
        }
    }

    for (const auto& tech : held) research[tech] = 1;
    return research;
}

/* One order for a province's wings, everywhere.
 *
 * The round-trip check compares lists by position, and the three places a
 * wing list is built do not agree on their own: the GD5 reader accumulates
 * into a std::map and comes out alphabetical, air.json is read in the order it
 * was written, and the sidecar restore APPENDS the roles GD5 could not fly to
 * whatever was already there. A map whose fighters crossed and whose
 * paratroops were carried therefore came home with the same aircraft in a
 * different order, and reported a role that had "changed" when nothing had.
 * Sorting by role costs nothing and makes the order a fact rather than an
 * accident of which reader ran. */
void sortWings(std::vector<AirGroup>& wings) {
    std::sort(wings.begin(), wings.end(),
              [](const AirGroup& a, const AirGroup& b) { return a.role < b.role; });
}

std::vector<std::string> airNodesToFly(const std::vector<AirGroup>& aircraft) {
    std::vector<std::string> nodes;
    for (const auto& g : aircraft) {
        if (g.count <= 0) continue;
        for (const auto& floor : kRoleFloors) {
            if (g.role != floor.role) continue;
            for (int i = 0; floor.nodes[i]; ++i) nodes.push_back(floor.nodes[i]);
        }
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return nodes;
}

/* The airfield a wing needs in order to exist.
 *
 * Two separate constraints, and the field has to satisfy both. CAPACITY: a
 * level 1 field holds 12 aircraft, level 2 holds 30 and level 3 holds 60, and
 * Open Doctrines clamps a listing to whatever the field holds, so too small a
 * field silently loses aeroplanes. CLASS: the game's own rule is that a level
 * 1 field flies transports and trainers, level 2 flies fighters and level 3
 * flies bombers, so a bomber wing on a level 1 field is a map that contradicts
 * the game it is written for.
 *
 * Returns 0 for no aircraft at all. The count that does not fit at level 3 is
 * the caller's to report; it is not this function's to hide. */
int airfieldLevelFor(const std::vector<AirGroup>& aircraft) {
    int planes = 0;
    int byClass = 0;
    for (const auto& g : aircraft) {
        if (g.count <= 0) continue;
        planes += g.count;
        int need = 1;
        if (g.role == "intercept" || g.role == "escort") need = 2;
        if (g.role == "bombing" || g.role == "ship_strike") need = 3;
        byClass = std::max(byClass, need);
    }
    if (planes <= 0) return 0;
    const int byCapacity = planes <= kAirfieldCapacity[1] ? 1
                           : planes <= kAirfieldCapacity[2] ? 2
                                                            : 3;
    return std::max(byClass, byCapacity);
}

}  // namespace dragoman
