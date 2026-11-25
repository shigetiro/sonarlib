// SPDX-License-Identifier: GPL-3.0-or-later
// State hashes (state.h), in deterministic mode: entries of bytes and of a function hash as XXH3 does over what
// they add, in the order added; the listener gets each boundary's tick and hash, and a change it makes shows from
// the next tick's hash; with nothing added nothing is hashed; shutdown forgets the entries and the listener. Where
// dumps are written (ELF hosts), a dump requested for a tick holds the state hashed at that tick.
#include "dump/compare.hpp"
#include "fs_test_util.hpp"

#include <sonar/hash.h>
#include <sonar/dev/dump.h>
#include <sonar/fs.h>
#include <sonar/runtime.h>
#include <sonar/dev/state.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(__ELF__) && __has_include(<link.h>)
#define SL_TEST_ELF 1
#endif

namespace {

// The game's state: a counter and a table hashed as their bytes, and an actor whose function leaves out its link.
struct Actor {
    int32_t id;
    float x;
    Actor* next;
    int16_t hp;
};

uint32_t counter;
uint8_t table[6];
Actor actor;

void reset_state() {
    counter = 1;
    for (uint8_t i = 0; i < sizeof table; ++i)
        table[i] = static_cast<uint8_t>(i + 1);
    actor = {7, 1.5f, nullptr, 30};
}

void hash_actor(void* user, sl_state_hasher* hasher) {
    const Actor& a = *static_cast<const Actor*>(user);
    sl_state_hash_bytes(hasher, &a.id, sizeof a.id);
    sl_state_hash_bytes(hasher, &a.x, sizeof a.x);
    sl_state_hash_bytes(hasher, &a.hp, sizeof a.hp);
}

const sl_state_desc counter_entry{"counter", &counter, sizeof counter, nullptr, nullptr};
const sl_state_desc table_entry{"table", table, sizeof table, nullptr, nullptr};
const sl_state_desc actor_entry{"actor", nullptr, 0, hash_actor, &actor};

struct Piece {
    const void* data;
    size_t size;
};

// What a boundary should give for these pieces in this order.
uint64_t hash_of(std::initializer_list<Piece> pieces) {
    sl_hash_state state;
    sl_hash_reset(&state, 0);
    for (const Piece& piece : pieces)
        sl_hash_update(&state, piece.data, piece.size);
    return sl_hash_digest(&state);
}

uint64_t hash_of_all() {
    return hash_of({{&counter, sizeof counter},
                    {table, sizeof table},
                    {&actor.id, sizeof actor.id},
                    {&actor.x, sizeof actor.x},
                    {&actor.hp, sizeof actor.hp}});
}

struct Call {
    uint64_t tick;
    uint64_t hash;
    uint64_t latest; // sl_state_get_hash() inside the listener
};

// Records each call; at tick `change_at` it also changes the counter, as a listener may change the game's state.
struct Listener {
    std::vector<Call> calls;
    uint64_t change_at = UINT64_MAX;

    static void record(void* user, uint64_t tick, uint64_t hash) {
        Listener& self = *static_cast<Listener*>(user);
        self.calls.push_back({tick, hash, sl_state_get_hash()});
        if (tick == self.change_at)
            ++counter;
    }
};

// sl_init for one test case; sl_shutdown at its end, which stops the runtime.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Starts the deterministic runtime, which runs tick 0's boundary.
void start() {
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
}

void wait_ticks(int count) {
    for (int i = 0; i < count; ++i)
        REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
}

// Every call's tick follows the one before from tick 0, and sl_state_get_hash() inside it gave its hash.
void check_calls(const Listener& listener) {
    for (size_t i = 0; i < listener.calls.size(); ++i) {
        CHECK_EQ(listener.calls[i].tick, uint64_t{i});
        CHECK_EQ(listener.calls[i].latest, listener.calls[i].hash);
    }
}

} // namespace

TEST_CASE("entries of bytes and of a function hash as XXH3 does over what they add, in the order added") {
    reset_state();
    CHECK_EQ(sl_state_add(&counter_entry), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_state_listen(Listener::record, nullptr), SL_ERROR_NOT_INITIALIZED);
    Library library;
    REQUIRE_EQ(sl_state_add(&counter_entry), SL_OK);
    REQUIRE_EQ(sl_state_add(&table_entry), SL_OK);
    REQUIRE_EQ(sl_state_add(&actor_entry), SL_OK);
    CHECK_EQ(sl_state_get_hash(), uint64_t{0});
    start();
    const uint64_t first = hash_of_all();
    CHECK_EQ(sl_state_get_hash(), first);

    // The actor's link is left out, its health is not.
    actor.next = &actor;
    wait_ticks(1);
    CHECK_EQ(sl_state_get_hash(), first);
    actor.hp = 29;
    wait_ticks(1);
    CHECK(sl_state_get_hash() != first);
    CHECK_EQ(sl_state_get_hash(), hash_of_all());

    // Each failure adds nothing, so the hash stays as it is.
    const uint64_t kept = sl_state_get_hash();
    CHECK_EQ(sl_state_add(nullptr), SL_ERROR_INVALID_ARGUMENT);
    const sl_state_desc no_name{nullptr, &counter, sizeof counter, nullptr, nullptr};
    CHECK_EQ(sl_state_add(&no_name), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_state_add(&counter_entry), SL_ERROR_INVALID_ARGUMENT);
    const sl_state_desc both{"both", &counter, sizeof counter, hash_actor, &actor};
    CHECK_EQ(sl_state_add(&both), SL_ERROR_INVALID_ARGUMENT);
    const sl_state_desc neither{"neither", nullptr, sizeof counter, nullptr, nullptr};
    CHECK_EQ(sl_state_add(&neither), SL_ERROR_INVALID_ARGUMENT);
    const sl_state_desc empty{"empty", &counter, 0, nullptr, nullptr};
    CHECK_EQ(sl_state_add(&empty), SL_ERROR_INVALID_ARGUMENT);
    wait_ticks(1);
    CHECK_EQ(sl_state_get_hash(), kept);
}

TEST_CASE("the listener gets each boundary's tick and hash, and a new entry counts from the next boundary") {
    reset_state();
    Library library;
    Listener listener;
    REQUIRE_EQ(sl_state_add(&counter_entry), SL_OK);
    REQUIRE_EQ(sl_state_listen(Listener::record, &listener), SL_OK);
    start();
    wait_ticks(2);
    REQUIRE_EQ(listener.calls.size(), size_t{3});
    CHECK_EQ(listener.calls[2].hash, hash_of({{&counter, sizeof counter}}));

    REQUIRE_EQ(sl_state_add(&table_entry), SL_OK);
    wait_ticks(1);
    REQUIRE_EQ(listener.calls.size(), size_t{4});
    CHECK_EQ(listener.calls[3].hash, hash_of({{&counter, sizeof counter}, {table, sizeof table}}));
    check_calls(listener);

    // Without a listener the hash goes on.
    REQUIRE_EQ(sl_state_listen(nullptr, nullptr), SL_OK);
    counter = 2;
    wait_ticks(2);
    CHECK_EQ(listener.calls.size(), size_t{4});
    CHECK_EQ(sl_state_get_hash(), hash_of({{&counter, sizeof counter}, {table, sizeof table}}));
    CHECK(sl_state_get_hash() != listener.calls[3].hash);
}

TEST_CASE("a change the listener makes at a tick leaves that tick's hash and changes the hash from the next") {
    reset_state();
    Library library;
    Listener listener;
    listener.change_at = 3;
    REQUIRE_EQ(sl_state_add(&counter_entry), SL_OK);
    REQUIRE_EQ(sl_state_listen(Listener::record, &listener), SL_OK);
    start();
    wait_ticks(3);
    CHECK_EQ(counter, uint32_t{2}); // the tick sees the change
    wait_ticks(1);
    REQUIRE_EQ(listener.calls.size(), size_t{5});
    check_calls(listener);
    const uint32_t before = 1;
    CHECK_EQ(listener.calls[3].hash, hash_of({{&before, sizeof before}}));
    CHECK_EQ(listener.calls[3].hash, listener.calls[2].hash);
    CHECK_EQ(listener.calls[4].hash, hash_of({{&counter, sizeof counter}}));
    CHECK(listener.calls[4].hash != listener.calls[3].hash);
}

TEST_CASE("with nothing added the listener is never called and the hash is 0") {
    Library library;
    Listener listener;
    REQUIRE_EQ(sl_state_listen(Listener::record, &listener), SL_OK);
    start();
    wait_ticks(3);
    CHECK(listener.calls.empty());
    CHECK_EQ(sl_state_get_hash(), uint64_t{0});
}

TEST_CASE("shutdown forgets the entries and the listener") {
    reset_state();
    Listener listener;
    {
        Library library;
        REQUIRE_EQ(sl_state_add(&counter_entry), SL_OK);
        REQUIRE_EQ(sl_state_add(&table_entry), SL_OK);
        REQUIRE_EQ(sl_state_listen(Listener::record, &listener), SL_OK);
        start();
        wait_ticks(1);
        CHECK_EQ(listener.calls.size(), size_t{2});
    }
    CHECK_EQ(sl_state_get_hash(), uint64_t{0});

    Library library;
    CHECK_EQ(sl_state_get_hash(), uint64_t{0});
    REQUIRE_EQ(sl_state_add(&actor_entry), SL_OK);
    start();
    wait_ticks(1);
    CHECK_EQ(listener.calls.size(), size_t{2});
    CHECK_EQ(sl_state_get_hash(),
             hash_of({{&actor.id, sizeof actor.id}, {&actor.x, sizeof actor.x}, {&actor.hp, sizeof actor.hp}}));
    CHECK_EQ(sl_state_add(&counter_entry), SL_OK);
}

#if SL_TEST_ELF
TEST_CASE("a dump requested for a tick holds the state hashed at that tick") {
    reset_state();
    sonar::test::TempDir tmp("dump");
    Library library;
    sl_fs_desc fs{};
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const std::string host = tmp.str();
    const sl_mount_desc mount{.name = "dumps",
                              .host_path = host.c_str(),
                              .flags = SL_MOUNT_WRITABLE,
                              .importer = nullptr,
                              .importer_version = 0};
    sl_mount id{};
    REQUIRE_EQ(sl_fs_mount(&mount, &id), SL_OK);

    Listener listener;
    REQUIRE_EQ(sl_state_add(&counter_entry), SL_OK);
    REQUIRE_EQ(sl_state_add(&table_entry), SL_OK);
    REQUIRE_EQ(sl_state_listen(Listener::record, &listener), SL_OK);
    const sl_dump_desc request{"dumps:tick3.sldump", 3};
    REQUIRE_EQ(sl_dump_request(&request), SL_OK);
    start();
    // The game changes its state in each tick.
    for (int i = 0; i < 4; ++i) {
        ++counter;
        table[i] = static_cast<uint8_t>(table[i] + 10);
        wait_ticks(1);
    }
    REQUIRE_EQ(listener.calls.size(), size_t{5});

    const std::string bytes = sonar::test::read_host_file(tmp / "tick3.sldump");
    sonar::dump::DumpView view;
    sonar::dump::Error error;
    REQUIRE(sonar::dump::read_dump(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), view, error));
    CHECK_EQ(view.tick, uint64_t{3});
    const uint8_t* dumped_counter =
        view.image_bytes(reinterpret_cast<uintptr_t>(&counter) - view.load_bias, sizeof counter);
    const uint8_t* dumped_table = view.image_bytes(reinterpret_cast<uintptr_t>(table) - view.load_bias, sizeof table);
    REQUIRE(dumped_counter != nullptr);
    REQUIRE(dumped_table != nullptr);
    CHECK_EQ(listener.calls[3].hash, hash_of({{dumped_counter, sizeof counter}, {dumped_table, sizeof table}}));
    CHECK(listener.calls[3].hash != listener.calls[4].hash);
}
#endif
