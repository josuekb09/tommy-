// Runs every scenario of test-vectors/timing.json against the C++ engine,
// with the procedure of docs/TIMING_SPEC.md §6 (same as vectors.test.ts).

#include <ArduinoJson.h>
#include <unity.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "../repo_file.h"
#include "timing.h"

using namespace tommy;

namespace {

JsonDocument vectors;
std::map<std::string, Profile> profiles;
JsonObjectConst scenario;
std::vector<std::string> names;

Profile profileFrom(JsonObjectConst p) {
  Profile out;
  out.green = p["green"].as<int32_t>();
  out.amber = p["amber"].as<int32_t>();
  out.red = p["red"].as<int32_t>();
  out.graceSeconds = p["graceSeconds"].as<int32_t>();
  out.disqualifyEnabled = p["disqualifyEnabled"].as<bool>();
  if (!p["graceUnderSeconds"].isNull()) out.graceUnderSeconds = p["graceUnderSeconds"].as<int32_t>();
  out.redOnly = p["redOnly"] | false;
  out.redAtExceed = std::string(p["redAt"] | "reach") == "exceed";
  out.overtimeNever = std::string(p["overtime"] | "afterGrace") == "never";
  return out;
}

std::string describe(const TimerEvent& e) {
  std::string s = std::string(toString(e.type)) + "@" + std::to_string(e.at) + " elapsed=" + std::to_string(e.elapsedMs);
  if (e.type == TimerEvent::Type::OffsetApplied) s += " ms=" + std::to_string(e.ms);
  if (e.type == TimerEvent::Type::Edited) s += " fromMs=" + std::to_string(e.fromMs) + " reason=" + e.reason;
  if (e.type == TimerEvent::Type::SignalChanged) s += std::string(" ") + toString(e.from) + "->" + toString(e.to);
  return s;
}

std::string describe(JsonObjectConst e) {
  std::string s = std::string(e["type"] | "") + "@" + std::to_string(e["at"].as<int64_t>()) +
                  " elapsed=" + std::to_string(e["elapsedMs"].as<int64_t>());
  const std::string type = e["type"] | "";
  if (type == "offsetApplied") s += " ms=" + std::to_string(e["ms"].as<int64_t>());
  if (type == "edited") s += " fromMs=" + std::to_string(e["fromMs"].as<int64_t>()) + " reason=" + std::string(e["reason"] | "");
  if (type == "signalChanged") s += std::string(" ") + (e["from"] | "") + "->" + (e["to"] | "");
  return s;
}

void fail(const std::string& message) { TEST_FAIL_MESSAGE(message.c_str()); }

void runScenario() {
  const std::string name = scenario["name"] | "";
  const std::string rule = scenario["withinRule"] | "grace";
  int64_t now = 0;
  Timer timer([&now] { return now; }, profiles.at(scenario["profile"] | ""), rule == "strict" ? WithinRule::Strict : WithinRule::Grace);
  std::vector<TimerEvent> events;
  timer.onEvent([&events](const TimerEvent& e) { events.push_back(e); });

  struct Point {
    int64_t at;
    int order;
    size_t index;
  };
  std::vector<Point> timeline;
  JsonArrayConst actions = scenario["actions"].as<JsonArrayConst>();
  JsonArrayConst expect = scenario["expect"].as<JsonArrayConst>();
  for (size_t i = 0; i < actions.size(); ++i) timeline.push_back({actions[i]["at"].as<int64_t>(), 0, i});
  for (size_t i = 0; i < expect.size(); ++i) timeline.push_back({expect[i]["at"].as<int64_t>(), 1, i});
  std::stable_sort(timeline.begin(), timeline.end(), [](const Point& a, const Point& b) {
    if (a.at != b.at) return a.at < b.at;
    if (a.order != b.order) return a.order < b.order;
    return a.index < b.index;
  });

  std::vector<size_t> ignored;
  for (const Point& point : timeline) {
    now = point.at;
    if (point.order == 0) {
      JsonObjectConst a = actions[point.index].as<JsonObjectConst>();
      const std::optional<ActionType> type = parseActionType(a["type"] | "");
      if (!type) return fail(name + ": unknown action type");
      if (!timer.dispatch(*type, a["ms"] | int64_t{0}, a["reason"] | "")) ignored.push_back(point.index);
      continue;
    }
    timer.tick();
    JsonObjectConst c = expect[point.index].as<JsonObjectConst>();
    const std::string where = name + " @" + std::to_string(now) + ": ";
    const State& state = timer.state();
    if (std::string(toString(state.status)) != (c["status"] | ""))
      return fail(where + "status " + toString(state.status) + ", expected " + (c["status"] | ""));
    if (timer.elapsedMs() != c["elapsedMs"].as<int64_t>())
      return fail(where + "elapsedMs " + std::to_string(timer.elapsedMs()) + ", expected " + std::to_string(c["elapsedMs"].as<int64_t>()));
    if (std::string(toString(timer.signal())) != (c["signal"] | ""))
      return fail(where + "signal " + toString(timer.signal()) + ", expected " + (c["signal"] | ""));
    if (!c["result"].isNull() && std::string(toString(timer.result())) != (c["result"] | ""))
      return fail(where + "result " + toString(timer.result()) + ", expected " + (c["result"] | ""));
    if (!c["offsetsMs"].isNull()) {
      std::vector<int64_t> expected;
      for (JsonVariantConst v : c["offsetsMs"].as<JsonArrayConst>()) expected.push_back(v.as<int64_t>());
      if (expected != state.offsetsMs) return fail(where + "offsetsMs differ");
    }
    if (!c["edits"].isNull()) {
      std::vector<TimeEdit> expected;
      for (JsonVariantConst e : c["edits"].as<JsonArrayConst>())
        expected.push_back(TimeEdit{e["at"].as<int64_t>(), e["fromMs"].as<int64_t>(), e["toMs"].as<int64_t>(), e["reason"] | ""});
      if (!(expected == state.edits)) return fail(where + "edits differ");
    }
  }

  std::vector<size_t> expectedIgnored;
  for (JsonVariantConst v : scenario["ignored"].as<JsonArrayConst>()) expectedIgnored.push_back(v.as<size_t>());
  if (ignored != expectedIgnored) return fail(name + ": ignored actions differ");

  if (!scenario["events"].isNull()) {
    JsonArrayConst expected = scenario["events"].as<JsonArrayConst>();
    for (size_t i = 0; i < std::max(expected.size(), events.size()); ++i) {
      const std::string got = i < events.size() ? describe(events[i]) : "(none)";
      const std::string want = i < expected.size() ? describe(expected[i].as<JsonObjectConst>()) : "(none)";
      if (got != want) return fail(name + ": event " + std::to_string(i) + " is " + got + ", expected " + want);
    }
  }
}

void test_vector_file_is_supported() {
  TEST_ASSERT_EQUAL_STRING("tommy-timing-vectors", vectors["format"] | "");
  TEST_ASSERT_EQUAL(1, vectors["version"].as<int>());
  TEST_ASSERT_GREATER_THAN(40, vectors["scenarios"].size());
}

// A few direct checks that do not depend on the vector file.
void test_js_trim_and_utf8() {
  TEST_ASSERT_EQUAL_STRING("Late start", trimJs("  Late start \t\n").c_str());
  TEST_ASSERT_EQUAL_STRING("", trimJs("   ").c_str());
  TEST_ASSERT_EQUAL_STRING("é", trimJs("\xC2\xA0\xC3\xA9\xE3\x80\x80").c_str());  // NBSP é ideographic space
}

void test_monotonic_clock_never_goes_back() {
  int64_t source = 1000;
  MonotonicClock clock([&source] { return source; });
  TEST_ASSERT_EQUAL_INT64(1000, clock());
  source = 900;
  TEST_ASSERT_EQUAL_INT64(1000, clock());
  source = 1500;
  TEST_ASSERT_EQUAL_INT64(1500, clock());
}

}  // namespace

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  const std::string text = readRepoFile("test-vectors/timing.json");
  const DeserializationError error = deserializeJson(vectors, text);
  if (text.empty() || error) {
    UnityPrint("Cannot read test-vectors/timing.json");
    UNITY_PRINT_EOL();
    RUN_TEST(test_vector_file_is_supported);
    return UNITY_END();
  }
  for (JsonPairConst p : vectors["profiles"].as<JsonObjectConst>()) profiles[p.key().c_str()] = profileFrom(p.value().as<JsonObjectConst>());
  RUN_TEST(test_vector_file_is_supported);
  RUN_TEST(test_js_trim_and_utf8);
  RUN_TEST(test_monotonic_clock_never_goes_back);
  JsonArrayConst scenarios = vectors["scenarios"].as<JsonArrayConst>();
  names.reserve(scenarios.size());
  for (JsonVariantConst s : scenarios) names.push_back(s["name"] | "");
  for (size_t i = 0; i < scenarios.size(); ++i) {
    scenario = scenarios[i].as<JsonObjectConst>();
    UnityDefaultTestRun(runScenario, names[i].c_str(), __LINE__);
  }
  return UNITY_END();
}
