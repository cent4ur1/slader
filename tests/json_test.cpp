#include "json.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void contains(const std::string& text, const std::string& expected, const char* message) {
    require(text.find(expected) != std::string::npos, message);
}

}  // namespace

int main() {
    using namespace sladar;
    radar_snapshot snapshot;
    snapshot.sequence = 42;
    snapshot.local_team = 3;
    snapshot.map = "map\"\\\n";
    snapshot.diagnostic = "bad\tvalue";
    snapshot.players.push_back(player_snapshot{.id = 7,
                                               .name = "name\"\\\n<b>",
                                               .weapon = "AK-47",
                                               .position = {1.25F, -2.5F, 3.0F},
                                               .yaw = 90.0F,
                                               .pitch = -10.0F,
                                               .health = 100,
                                               .armor = 50,
                                               .team = 2,
                                               .alive = true,
                                               .local = false,
                                               .spotted = true,
                                               .competitive_color = 0});
    snapshot.items.push_back(
        world_item_snapshot{9, world_item_kind::grenade, "Smoke Grenade", {4, 5, 6}, grenade_type::smoke, false});
    snapshot.items.push_back(world_item_snapshot{10, world_item_kind::equipment, "AK-47", {4, 5, 6}, {}, {}});
    snapshot.players.push_back(player_snapshot{});
    snapshot.players.back().name = std::string{"A\xF0\x28\x8C\x28", 4};
    const auto json = snapshot_json(snapshot);
    contains(json, "\"sequence\":42", "sequence is required");
    contains(json, "\"name\":\"name\\\"\\\\\\n<b>\"", "names must be JSON escaped");
    contains(json, "\"kind\":\"grenade\"", "grenade kind must be stable");
    contains(json, "\"grenadeType\":\"smoke\",\"smokeActive\":false", "grenade type and state must be serialized");
    contains(json, "\"kind\":\"equipment\",\"name\":\"AK-47\"", "equipment must be serialized separately");
    contains(json, "\"competitiveColor\":0", "the first competitive color must be serialized");
    contains(json, "\"localTeam\":3", "local team must be present");
    contains(json, "\\ufffd", "invalid UTF-8 must be replaced");
    require(json.find('\n') == std::string::npos, "control characters must not leak into JSON");

    snapshot.players.clear();
    snapshot.items.clear();
    snapshot.players.push_back(player_snapshot{});
    snapshot.players[0].position.x = std::numeric_limits<float>::quiet_NaN();
    const auto unavailable = snapshot_json(snapshot);
    contains(unavailable, "\"x\":null", "non-finite coordinates must become null");
    contains(unavailable, "\"source\":\"waiting\"", "an uninitialized source must be shown as waiting");
    contains(unavailable, "\"armor\":null", "missing armor must be null");
    contains(unavailable, "\"yaw\":null", "missing facing must be null");
    contains(unavailable, "\"pitch\":null", "missing pitch must be null");
    contains(unavailable, "\"spotted\":null", "missing spotted state must be null");
    contains(unavailable, "\"competitiveColor\":null", "missing competitive color must be null");
    snapshot.players[0].spotted = false;
    contains(snapshot_json(snapshot), "\"spotted\":false", "reported unspotted must remain false");

    contains(health_json(true, 42, "ready\n", false, 15), "\"live\":true", "health must report liveness");
    contains(health_json(true, 42, "ready\n", false, 15), "\"status\":\"ready\\n\"",
             "health status must escape controls");
    contains(map_json(map_calibration{"de_test", "radar.png", -10.0F, 20.0F, 5.5F}), "\"positionX\":-10",
             "map calibration must be serialized");
    std::cout << "json tests passed\n";
}
