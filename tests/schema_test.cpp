#include "schema.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__linux__) && defined(__x86_64__)
#include <elf.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>
#endif

namespace {

constexpr std::uintptr_t base = 0x10000000;
constexpr std::size_t image_size = 0x100000;
constexpr std::size_t identity_size = 0x80;
constexpr std::uint32_t serial = 0x40000000U;
constexpr std::uint32_t invalid_handle = 0xffffffffU;

constexpr std::size_t entity_global = 0x20000;
constexpr std::size_t local_global = 0x20008;
constexpr std::size_t names = 0x30000;
constexpr std::size_t descriptors = 0x40000;
constexpr std::size_t entity_system = 0x50000;
constexpr std::size_t identities = 0x60000;
constexpr std::size_t local_controller = 0x70000;
constexpr std::size_t enemy_controller = 0x71000;
constexpr std::size_t local_pawn = 0x72000;
constexpr std::size_t enemy_pawn = 0x73000;
constexpr std::size_t local_node = 0x74000;
constexpr std::size_t enemy_node = 0x75000;
constexpr std::size_t grenade_node = 0x76000;
constexpr std::size_t bomb_node = 0x77000;
constexpr std::size_t services = 0x78000;
constexpr std::size_t weapon_entity = 0x79000;
constexpr std::size_t grenade_entity = 0x7a000;
constexpr std::size_t bomb_entity = 0x7b000;

constexpr std::ptrdiff_t entity_list = 0x18;
constexpr std::ptrdiff_t pawn_handle = 0x110;
constexpr std::ptrdiff_t player_name = 0x140;
constexpr std::ptrdiff_t health = 0x180;
constexpr std::ptrdiff_t life_state = 0x190;
constexpr std::ptrdiff_t team = 0x1a0;
constexpr std::ptrdiff_t armor = 0x1c0;
constexpr std::ptrdiff_t scene_node = 0x200;
constexpr std::ptrdiff_t origin = 0x40;
constexpr std::ptrdiff_t eye_angles = 0x220;
constexpr std::ptrdiff_t weapon_services = 0x240;
constexpr std::ptrdiff_t active_weapon = 0x88;
constexpr std::ptrdiff_t owner = 0x280;
constexpr std::ptrdiff_t designer_name = 0x20;
constexpr std::ptrdiff_t spotted_state = 0x2c0;
constexpr std::ptrdiff_t spotted = 0;
constexpr std::ptrdiff_t competitive_color = 0x318;
constexpr std::ptrdiff_t smoke_active = 0x325;
constexpr std::ptrdiff_t smoke_detonation_position = 0x370;
constexpr std::ptrdiff_t incendiary = 0x33e;

class fake_memory final : public sladar::process_memory {
public:
    std::array<std::uint8_t, image_size> data{};
    std::uintptr_t unreadable{};
    std::function<void(std::uintptr_t)> after_read;

    [[nodiscard]] bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept override {
        if (address == unreadable || address < base || address - base > data.size() ||
            size > data.size() - (address - base)) {
            return false;
        }
        std::memcpy(output, data.data() + (address - base), size);
        if (after_read)
            after_read(address);
        return true;
    }

    [[nodiscard]] std::vector<sladar::memory_region> regions() const override {
        return {{.start = base,
                 .end = base + 0x10000,
                 .readable = true,
                 .writable = false,
                 .executable = true,
                 .path = "/fake/libclient.so"},
                {.start = base + 0x10000,
                 .end = base + names,
                 .readable = true,
                 .writable = true,
                 .executable = false,
                 .path = "/fake/libclient.so"},
                {.start = base + names, .end = base + data.size(), .readable = true, .path = "/fake/libclient.so"}};
    }
};

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

#if defined(__linux__) && defined(__x86_64__)
void check_linux_zero_fill() {
    const auto page_size = ::sysconf(_SC_PAGESIZE);
    require(page_size > 0, "could not get Linux page size");
    const auto page = static_cast<std::size_t>(page_size);
    char path[] = "/tmp/sladar-elf-XXXXXX";
    const auto fd = ::mkstemp(path);
    require(fd >= 0 && ::ftruncate(fd, 2 * page) == 0, "could not create ELF fixture");

    Elf64_Ehdr elf{};
    std::memcpy(elf.e_ident, ELFMAG, SELFMAG);
    elf.e_ident[EI_CLASS] = ELFCLASS64;
    elf.e_ident[EI_DATA] = ELFDATA2LSB;
    elf.e_machine = EM_X86_64;
    elf.e_type = ET_DYN;
    elf.e_phoff = sizeof(elf);
    elf.e_phentsize = sizeof(Elf64_Phdr);
    elf.e_phnum = 2;
    std::array<Elf64_Phdr, 2> segments{};
    segments[0].p_type = PT_LOAD;
    segments[0].p_flags = PF_R;
    segments[0].p_filesz = page;
    segments[0].p_memsz = page;
    segments[1].p_type = PT_LOAD;
    segments[1].p_flags = PF_R | PF_W;
    segments[1].p_offset = page;
    segments[1].p_vaddr = page;
    segments[1].p_filesz = page - 64;
    segments[1].p_memsz = page + 128;
    require(::pwrite(fd, &elf, sizeof(elf), 0) == sizeof(elf) &&
                ::pwrite(fd, segments.data(), sizeof(segments), sizeof(elf)) == sizeof(segments),
            "could not write ELF fixture");

    auto* mapping =
        static_cast<std::byte*>(::mmap(nullptr, 4 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    require(mapping != MAP_FAILED, "could not reserve fixture mapping");
    require(
        ::mmap(mapping, page, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, 0) == mapping &&
            ::mmap(mapping + page, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, fd, page) == mapping + page,
        "could not map ELF file pages");
    ::close(fd);

    const auto address = reinterpret_cast<std::uintptr_t>(mapping);
    std::string error;
    const auto memory = sladar::attach_process(static_cast<std::uint32_t>(::getpid()), error);
    require(memory != nullptr, error.c_str());
    const auto owns = [&](std::uintptr_t target, std::size_t size) {
        const auto regions = memory->module_regions(path);
        return std::any_of(regions.begin(), regions.end(), [&](const auto& region) {
            return region.readable && region.writable && !region.executable && region.contains(target, size);
        });
    };
    const auto tail = address + 2 * page;
    require(owns(tail + 120, 8), "ELF zero-fill target must belong to module");
    require(!owns(tail + 121, 8) && !owns(tail + page, 8), "zero-fill attribution must stop at p_memsz");
#if defined(PR_SET_VMA_ANON_NAME)
    if (::prctl(PR_SET_VMA, PR_SET_VMA_ANON_NAME, tail, 2 * page, " glibc: .bss") == 0) {
        require(owns(tail, 8), "glibc-named zero-fill target must belong to module");
    }
#endif
    require(::mprotect(mapping + 2 * page, 2 * page, PROT_READ) == 0, "could not protect fixture tail");
    require(!owns(tail, 8), "read-only anonymous mapping must fail writable target validation");

    ::munmap(mapping, 4 * page);
    ::unlink(path);
}
#endif

struct fixture {
    std::shared_ptr<fake_memory> memory = std::make_shared<fake_memory>();
    std::size_t next_name = names;
    std::size_t next_descriptor = descriptors;

    static std::uintptr_t address(std::size_t offset) {
        return base + offset;
    }

    template <typename T>
    void put(std::size_t offset, const T& value) {
        static_assert(sizeof(T) <= 16);
        require(offset <= memory->data.size() && sizeof(T) <= memory->data.size() - offset, "fixture write overflow");
        std::memcpy(memory->data.data() + offset, &value, sizeof(value));
    }

    void bytes(std::size_t offset, std::string_view value) {
        require(offset <= memory->data.size() && value.size() <= memory->data.size() - offset,
                "fixture byte write overflow");
        std::memcpy(memory->data.data() + offset, value.data(), value.size());
    }

    std::uintptr_t text(std::string_view value) {
        const auto result = address(next_name);
        bytes(next_name, value);
        put(next_name + value.size(), std::uint8_t{0});
        next_name += (value.size() + 8U) & ~7U;
        require(next_name < descriptors, "fixture name space exhausted");
        return result;
    }

    void field(std::string_view name, std::ptrdiff_t offset) {
        put(next_descriptor, text(name));
        put(next_descriptor + 16, static_cast<std::uint32_t>(offset));
        next_descriptor += 32;
    }

    void schema_class(std::string_view name, std::uint32_t size,
                      std::initializer_list<std::pair<std::string_view, std::ptrdiff_t>> fields) {
        const auto field_table = next_descriptor;
        for (const auto& [field_name, offset] : fields) {
            field(field_name, offset);
        }
        put(next_descriptor, text(name));
        put(next_descriptor + 24, size);
        put(next_descriptor + 28, static_cast<std::uint16_t>(fields.size()));
        put(next_descriptor + 40, address(field_table));
        next_descriptor += 64;
    }

    void signatures() {
        bytes(0x1000, std::string_view{"\x4c\x63\0\0\0\0\0\x48\x89\x1d\0\0\0\0", 14});
        const auto entity_displacement = static_cast<std::int32_t>(address(entity_global) - (address(0x1000) + 14));
        put(0x1000 + 10, entity_displacement);

        bytes(0x1100, std::string_view{"\x4c\x8d\x6f\0\x41\x54\x53\x48\x89\xfb\x48\x83\xec\0\x48\x89\x07\x48", 18});
        put(0x1100 + 3, static_cast<std::int8_t>(entity_list));

        bytes(0x1200, std::string_view{"\x48\x83\x3d\0\0\0\0\0\x0f\x95\xc0\xc3", 12});
        const auto local_displacement = static_cast<std::int32_t>(address(local_global) - (address(0x1200) + 8));
        put(0x1200 + 3, local_displacement);

        bytes(0x1400, std::string_view{"\x84\xc0\x75\0\x8b\x8f\0\0\0\0", 10});
        put(0x1400 + 6, static_cast<std::int32_t>(pawn_handle));
    }

    void schema(std::ptrdiff_t armor_offset, std::uint32_t node_size) {
        schema_class("CEntityIdentity", identity_size, {{"m_designerName", designer_name}});
        schema_class("CBasePlayerController", 0x400, {{"m_iszPlayerName", player_name}});
        schema_class("CCSPlayerController", 0x480, {{"m_iCompTeammateColor", competitive_color}});
        schema_class("C_SmokeGrenadeProjectile", 0x480,
                     {{"m_bDidSmokeEffect", smoke_active}, {"m_vSmokeDetonationPos", smoke_detonation_position}});
        schema_class("C_MolotovProjectile", 0x480, {{"m_bIsIncGrenade", incendiary}});
        schema_class("C_BaseEntity", 0x400,
                     {{"m_iHealth", health},
                      {"m_lifeState", life_state},
                      {"m_iTeamNum", team},
                      {"m_pGameSceneNode", scene_node},
                      {"m_hOwnerEntity", owner}});
        schema_class("CGameSceneNode", node_size, {{"m_vecAbsOrigin", origin}});
        schema_class("C_BasePlayerPawn", 0x400, {{"m_pWeaponServices", weapon_services}});
        schema_class("CPlayer_WeaponServices", 0x100, {{"m_hActiveWeapon", active_weapon}});
        schema_class(
            "C_CSPlayerPawn", 0x400,
            {{"m_ArmorValue", armor_offset}, {"m_angEyeAngles", eye_angles}, {"m_entitySpottedState", spotted_state}});
        put(0x38000, text("m_bSpotted"));
        put(0x38010, std::uint32_t{0});
        put(0x38020, text("m_bSpottedByMask"));
        put(0x38030, std::uint32_t{1});
    }

    void identity(std::size_t index, std::size_t entity, std::uintptr_t designer = 0) {
        const auto record = identities + index * identity_size;
        put(record, address(entity));
        put(record + 16, static_cast<std::uint32_t>(serial | index));
        put(record + designer_name, designer);
    }

    void pawn(std::size_t address_offset, std::size_t node_offset, std::int32_t health_value, std::uint8_t team_value,
              std::int32_t armor_value, sladar::vec3 angles, bool is_spotted) {
        put(address_offset + health, health_value);
        put(address_offset + life_state, std::uint8_t{0});
        put(address_offset + team, team_value);
        put(address_offset + armor, armor_value);
        put(address_offset + scene_node, address(node_offset));
        put(address_offset + eye_angles, angles);
        put(address_offset + spotted_state + spotted, std::uint8_t{is_spotted});
    }

    explicit fixture(std::ptrdiff_t armor_offset = armor, std::uint32_t node_size = 0x100) {
        signatures();
        schema(armor_offset, node_size);
        put(entity_global, address(entity_system));
        put(local_global, address(local_controller));
        put(entity_system + entity_list, address(identities));

        identity(1, local_controller);
        identity(2, enemy_controller);
        identity(65, local_pawn);
        identity(66, enemy_pawn);
        identity(67, weapon_entity, text("weapon_ak47"));
        identity(68, grenade_entity, text("flashbang_projectile"));
        identity(69, bomb_entity, text("planted_c4"));

        put(local_controller + pawn_handle, static_cast<std::uint32_t>(serial | 65));
        put(enemy_controller + pawn_handle, static_cast<std::uint32_t>(serial | 66));
        put(local_controller + competitive_color, std::int32_t{4});
        put(enemy_controller + competitive_color, std::int32_t{5});
        bytes(local_controller + player_name, std::string_view{"Local \"Radar\"", 13});
        bytes(enemy_controller + player_name, std::string_view{"Enemy\nName", 10});
        pawn(local_pawn, local_node, 100, 2, 90, {5.0F, 90.0F, 0.0F}, true);
        pawn(enemy_pawn, enemy_node, 75, 3, 40, {0.0F, 180.0F, 0.0F}, true);
        put(local_pawn + weapon_services, address(services));
        put(services + active_weapon, static_cast<std::uint32_t>(serial | 67));

        put(local_node + origin, sladar::vec3{100.0F, 200.0F, 0.0F});
        put(enemy_node + origin, sladar::vec3{-50.0F, 300.0F, 0.0F});
        put(grenade_entity + scene_node, address(grenade_node));
        put(grenade_node + origin, sladar::vec3{20.0F, 30.0F, 40.0F});
        put(bomb_entity + scene_node, address(bomb_node));
        put(bomb_node + origin, sladar::vec3{-20.0F, 80.0F, 0.0F});
        put(weapon_entity + owner, invalid_handle);
        put(bomb_entity + owner, invalid_handle);
    }

    sladar::radar_bindings resolve() {
        sladar::radar_bindings bindings;
        std::string error;
        sladar::schema_resolver resolver(memory, "/fake/libclient.so");
        require(resolver.resolve(bindings, error), error.c_str());
        return bindings;
    }
};

}  // namespace

int main() {
#if defined(__linux__) && defined(__x86_64__)
    check_linux_zero_fill();
#endif
    fixture valid;
    require(valid.memory->value<std::uintptr_t>(fixture::address(entity_global)) == fixture::address(entity_system),
            "entity-system fixture pointer is incorrect");
    require(valid.memory->value<std::uintptr_t>(fixture::address(entity_system + entity_list)) ==
                fixture::address(identities),
            "identity-chunk fixture pointer is incorrect");
    require(valid.memory->value<std::uintptr_t>(fixture::address(identities + identity_size)) ==
                fixture::address(local_controller),
            "controller fixture pointer is incorrect");
    require(valid.memory->value<std::uint32_t>(fixture::address(identities + identity_size + 16)) == (serial | 1U),
            "controller fixture handle is incorrect");
    const auto bindings = valid.resolve();
    require(bindings.entity_system == fixture::address(entity_global) &&
                bindings.local_controller == fixture::address(local_global) && bindings.entity_list == entity_list &&
                bindings.identity_size == static_cast<std::ptrdiff_t>(identity_size),
            "resolver did not preserve core entity bindings");
    require(bindings.pawn_handle == pawn_handle && bindings.player_name == player_name && bindings.armor == armor &&
                bindings.eye_angles == eye_angles && bindings.spotted == spotted,
            "resolver did not preserve decoded schema offsets");
    require(bindings.competitive_color == competitive_color && bindings.smoke_active == smoke_active &&
                bindings.smoke_detonation_position == smoke_detonation_position && bindings.incendiary == incendiary,
            "resolver did not find optional grenade state and competitive color");

    sladar::live_source source(valid.memory, bindings, 123);
    auto snapshot = source.capture(77);
    require(snapshot.sequence == 77 && snapshot.diagnostic.empty(), "valid synthetic capture failed");
    require(snapshot.players.size() == 2, "expected two players");
    require(snapshot.local_team == 2, "local team was not captured");
    require(snapshot.players[0].local && snapshot.players[0].name == "Local \"Radar\"",
            "inline local player name was not captured");
    require(snapshot.players[0].weapon == "AK-47" && snapshot.players[0].armor == 90,
            "weapon or armor was not captured");
    require(snapshot.players[1].name == "Enemy\nName" && snapshot.players[1].spotted == true &&
                snapshot.players[1].yaw == 180.0F,
            "enemy metadata was not captured");
    require(snapshot.players[0].competitive_color == 4 && !snapshot.players[1].competitive_color,
            "competitive colors outside the five assigned slots must be unavailable");
    require(snapshot.items.size() == 2, "grenade and planted C4 were not captured");
    require(snapshot.items[0].kind == sladar::world_item_kind::grenade &&
                snapshot.items[0].grenade == sladar::grenade_type::flashbang &&
                snapshot.items[1].kind == sladar::world_item_kind::bomb,
            "world item kinds are incorrect");

    valid.put(weapon_entity + scene_node, fixture::address(local_node));
    valid.put(weapon_entity + owner, static_cast<std::uint32_t>(serial | 65));
    require(source.capture(78).items.size() == 2, "held weapons must be excluded");
    valid.put(weapon_entity + owner, invalid_handle);
    const auto dropped = source.capture(79);
    require(dropped.items.size() == 3 && dropped.items[0].kind == sladar::world_item_kind::equipment &&
                dropped.items[0].name == "AK-47",
            "unowned weapon with a position must be captured");
    valid.memory->unreadable = fixture::address(weapon_entity + owner);
    require(source.capture(80).items.size() == 2, "unreadable ownership must exclude equipment");
    valid.memory->unreadable = 0;
    valid.memory->after_read = [&](std::uintptr_t address) {
        if (address == fixture::address(weapon_entity + owner)) {
            valid.put(weapon_entity + owner, static_cast<std::uint32_t>(serial | 65));
        }
    };
    require(source.capture(81).items.size() == 2, "equipment picked up during capture must be excluded");
    valid.memory->after_read = {};
    valid.identity(67, weapon_entity, valid.text("item_defuser"));
    valid.put(weapon_entity + owner, invalid_handle);
    const auto kit = source.capture(82);
    require(kit.items.size() == 3 && kit.items.front().kind == sladar::world_item_kind::equipment &&
                kit.items.front().name == "Defuse Kit",
            "dropped defuse kits must be captured as equipment");
    valid.identity(67, weapon_entity, valid.text("weapon_ak47"));
    valid.put(weapon_entity + owner, static_cast<std::uint32_t>(serial | 65));

    valid.identity(68, grenade_entity, valid.text("smokegrenade_projectile"));
    const auto thrown_smoke = source.capture(83).items[0];
    require(thrown_smoke.smoke_active == false && thrown_smoke.position.x == 20.0F,
            "thrown smoke must use the projectile origin");
    valid.put(grenade_entity + smoke_active, std::uint8_t{1});
    valid.put(grenade_entity + smoke_detonation_position, sladar::vec3{50.0F, 60.0F, 70.0F});
    const auto active_smoke = source.capture(84).items[0];
    require(active_smoke.smoke_active == true && active_smoke.position.x == 50.0F,
            "active smoke must use the detonation position");
    valid.memory->unreadable = fixture::address(grenade_entity + smoke_active);
    const auto unknown_smoke = source.capture(85).items[0];
    require(!unknown_smoke.smoke_active && unknown_smoke.position.x == 20.0F,
            "missing smoke state must preserve the projectile marker");
    valid.memory->unreadable = 0;
    valid.identity(68, grenade_entity, valid.text("molotov_projectile"));
    valid.put(grenade_entity + incendiary, std::uint8_t{1});
    require(source.capture(86).items[0].grenade == sladar::grenade_type::incendiary,
            "shared molotov projectile must use the incendiary flag");
    valid.identity(68, grenade_entity, valid.text("inferno"));
    require(source.capture(87).items[0].grenade == sladar::grenade_type::fire,
            "inferno must be captured as ground fire");

    const auto weapon_label_address =
        valid.memory->value<std::uintptr_t>(fixture::address(identities + 67 * identity_size + designer_name));
    valid.memory->after_read = [&](std::uintptr_t address) {
        if (address == weapon_label_address) {
            valid.put(services + active_weapon, invalid_handle);
        }
    };
    require(source.capture(88).players[0].weapon.empty(), "weapon switch during a read must discard its label");
    valid.memory->after_read = {};

    fixture malformed_optional{armor + 1};
    const auto optional_bindings = malformed_optional.resolve();
    require(optional_bindings.armor == -1 && optional_bindings.eye_angles == eye_angles,
            "malformed armor must disable only armor during resolution");

    fixture duplicate_spotted;
    duplicate_spotted.schema_class("CEntitySpottedState", 16, {{"m_bSpotted", 0}});
    duplicate_spotted.schema_class("CEntitySpottedState", 16, {{"m_bSpotted", 0}});
    const auto spotted_bindings = duplicate_spotted.resolve();
    require(spotted_bindings.spotted == -1 && spotted_bindings.armor == armor,
            "ambiguous spotted metadata must disable spotted, including the adjacent fallback");

    fixture crossed_width{armor, static_cast<std::uint32_t>(origin + 4)};
    sladar::schema_resolver width_resolver(crossed_width.memory, "/fake/libclient.so");
    sladar::radar_bindings width_bindings;
    std::string width_error;
    require(
        !width_resolver.resolve(width_bindings, width_error) && width_error.find("m_vecAbsOrigin") != width_error.npos,
        "a vector crossing the end of its class must fail resolution");

    valid.bytes(0x1300, std::string_view{"\x4c\x63\0\0\0\0\0\x48\x89\x1d\0\0\0\0", 14});
    valid.put(0x1300 + 10, static_cast<std::int32_t>(valid.address(entity_global) - (valid.address(0x1300) + 14)));
    sladar::radar_bindings ignored;
    std::string error;
    sladar::schema_resolver duplicate_resolver(valid.memory, "/fake/libclient.so");
    require(!duplicate_resolver.resolve(ignored, error) && error.find("entity-system") != std::string::npos,
            "duplicate entity signature must fail closed");

    fixture fixture_stale;
    const auto stale_bindings = fixture_stale.resolve();
    fixture_stale.put(local_controller + pawn_handle, static_cast<std::uint32_t>((serial + 0x10000U) | 65));
    sladar::live_source stale_source(fixture_stale.memory, stale_bindings, 123);
    const auto stale = stale_source.capture(78);
    require(stale.players.size() == 1 && !stale.players[0].local, "stale full pawn serial must exclude the player");

    fixture fixture_invalid;
    const auto invalid_bindings = fixture_invalid.resolve();
    fixture_invalid.put(enemy_node + origin, sladar::vec3{std::numeric_limits<float>::quiet_NaN(), 300.0F, 0.0F});
    sladar::live_source invalid_source(fixture_invalid.memory, invalid_bindings, 123);
    const auto invalid = invalid_source.capture(79);
    require(invalid.players.size() == 1 && invalid.players[0].local, "non-finite origin must exclude the player");

    fixture read_failure;
    const auto read_failure_bindings = read_failure.resolve();
    sladar::live_source read_failure_source(read_failure.memory, read_failure_bindings, 123);
    read_failure.memory->unreadable = fixture::address(enemy_node + origin);
    require(read_failure_source.capture(80).players.size() == 1, "unreadable position must exclude the player");
    read_failure.memory->unreadable = fixture::address(enemy_pawn + health);
    require(read_failure_source.capture(81).players.size() == 1, "unreadable health must exclude the player");
    read_failure.memory->unreadable = fixture::address(grenade_node + origin);
    require(read_failure_source.capture(82).items.size() == 1, "unreadable position must exclude the world item");

    read_failure.memory->unreadable = fixture::address(identities);
    const auto degraded = read_failure_source.capture(83);
    require(degraded.degraded && degraded.source == sladar::source_mode::live && degraded.items.empty(),
            "failed chunk copies must report a degraded live capture");

    auto missing_optional = stale_bindings;
    missing_optional.armor = -1;
    missing_optional.eye_angles = -1;
    missing_optional.spotted = -1;
    sladar::live_source optional_source(fixture_stale.memory, missing_optional, 123);
    const auto optional = optional_source.capture(80);
    require(optional.source == sladar::source_mode::live && optional.players.size() == 1 &&
                !optional.players[0].armor && !optional.players[0].yaw && !optional.players[0].pitch &&
                !optional.players[0].spotted,
            "missing optional bindings must remain unavailable");

    std::cout << "schema tests passed\n";
}
