#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "kv.h"
#include <thread>
#include <chrono>

TEST_CASE("LWW basic set/get") {
  KVStore kv;

  kv.set("k1", "v1", 100);
  auto r1 = kv.get("k1");

  REQUIRE(r1.has_value());
  CHECK(r1->data == "v1");
  CHECK(r1->ts == 100);
}

TEST_CASE("LWW overwrite with larger timestamp") {
  KVStore kv;

  kv.set("k1", "old", 100);
  kv.set("k1", "new", 200);

  auto r = kv.get("k1");
  REQUIRE(r.has_value());
  CHECK(r->data == "new");
  CHECK(r->ts == 200);
}

TEST_CASE("LWW ignore smaller timestamp") {
  KVStore kv;

  kv.set("k1", "new", 200);
  kv.set("k1", "old", 100);   // 应被忽略（你之后可加逻辑）

  auto r = kv.get("k1");
  REQUIRE(r.has_value());
  CHECK(r->data == "new"); // ⚠️ 当前实现是覆盖
}
