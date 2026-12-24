// Specs as tests (docs/tech-stack-decision.html#docs-integration): these cases are read
// from the machine-readable tables in docs/, not copied into the test.
#include <doctest/doctest.h>

#include <fstream>
#include <regex>
#include <sstream>
#include <string>

#include "onward/combat_rules.hpp"

namespace {

std::string read_doc(const std::string& name) {
    std::ifstream in(std::string(ONWARD_DOCS_DIR) + "/" + name);
    REQUIRE_MESSAGE(in.good(), "cannot open docs/" << name);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

}  // namespace

TEST_CASE("combat-spec: final_hit_damage reference table") {
    const std::string html = read_doc("combat-spec.html");
    const std::regex row(
        R"re(<tr data-raw-hit-damage="(-?\d+)" data-flat-armor="(-?\d+)" data-final-hit-damage="(-?\d+)")re");
    int cases = 0;
    for (auto it = std::sregex_iterator(html.begin(), html.end(), row); it != std::sregex_iterator(); ++it) {
        const int raw = std::stoi((*it)[1]);
        const int armor = std::stoi((*it)[2]);
        const int expected = std::stoi((*it)[3]);
        CAPTURE(raw);
        CAPTURE(armor);
        CHECK(onward::final_hit_damage(raw, armor) == expected);
        ++cases;
    }
    // Guard against the table markup changing and silently yielding zero cases.
    CHECK(cases >= 4);
}

TEST_CASE("combat-spec: armor floor matches the combat-constants block") {
    const std::string html = read_doc("combat-spec.html");
    std::smatch m;
    REQUIRE(std::regex_search(html, m, std::regex(R"re("armor_floor":\s*(\d+))re")));
    CHECK(std::stoi(m[1]) == onward::kArmorFloor);
}
