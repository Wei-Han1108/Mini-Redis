#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "utils.h" 

#include "kv.h"   
#include <string>

TEST_CASE("Basic SET / GET") {
    KVStore kv;

    kv.set("a", "1", 1);
    auto v = kv.get("a");

    CHECK(v.has_value());
    CHECK(v->data == "1");
    CHECK(v->ts == 1);
}

TEST_CASE("Overwrite") {
    KVStore kv;

    kv.set("a", "1", 1);
    kv.set("a", "2", 2);

    auto v = kv.get("a");
    CHECK(v);
    CHECK(v->data == "2");
    CHECK(v->ts == 2);
}

TEST_CASE("Delete") {
    KVStore kv;

    kv.set("a", "1", 1);
    CHECK(kv.del("a", now_ms()) == true);
    CHECK(!kv.get("a"));
}

TEST_CASE("Mass insert") {
    KVStore kv;

    for (int i = 0; i < 2000; ++i) {
        kv.set("k" + std::to_string(i), "v", i);
    }

    for (int i = 0; i < 2000; ++i) {
        auto v = kv.get("k" + std::to_string(i));
        CHECK(v);
    }
}
