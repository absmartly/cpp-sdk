# A/B Smartly SDK

A/B Smartly - C++ SDK

## Compatibility

The A/B Smartly C++ SDK is compatible with C++17 and later. It requires a compiler with C++17 support (GCC 7+, Clang 5+, MSVC 2017+). The SDK uses [nlohmann/json](https://github.com/nlohmann/json) for JSON handling, which is automatically fetched via CMake's FetchContent.

## Installation

### CMake (FetchContent)

Add the following to your `CMakeLists.txt` to include the SDK directly from the repository:

```cmake
include(FetchContent)

FetchContent_Declare(
  absmartly-sdk
  GIT_REPOSITORY https://github.com/absmartly/cpp-sdk.git
  GIT_TAG main
)
FetchContent_MakeAvailable(absmartly-sdk)

target_link_libraries(your_target PRIVATE absmartly-sdk)
```

For production builds, replace `main` with a reviewed, fixed commit SHA (or a published release tag) so updates cannot change your build unexpectedly. SDK tests default to off when included as a dependency; a standalone build enables them by default.

### CMake (Local)

If you have cloned the repository locally, you can add it as a subdirectory:

```cmake
add_subdirectory(path/to/cpp-sdk)
target_link_libraries(your_target PRIVATE absmartly-sdk)
```

### Building from Source

```bash
mkdir build && cd build
cmake ..
cmake --build .
```

To build without tests:

```bash
cmake -DABSMARTLY_BUILD_TESTS=OFF ..
cmake --build .
```

### Installed Package / Release Archives

Each GitHub release (`v*` tag) attaches `absmartly-cpp-sdk-<version>-Linux.tar.gz`
and `.zip` archives built by CPack. They contain the static library, the SDK
headers (plus the bundled nlohmann/json headers) and a CMake package config. You
can also install from source with `cmake --install build --prefix <prefix>`.

Consume an installed copy with `find_package` (libcurl must be available on the
system):

```cmake
find_package(absmartly-sdk 1.0 REQUIRED)
target_link_libraries(your_target PRIVATE absmartly::absmartly-sdk)
```

The package's version check (`SameMajorVersion`) selects a package with the same
major version; it is not a binary-compatibility guarantee. Public types such as
`ContextData`, `ExperimentData` and `Context` gain fields in 1.1.0 and 1.2.0.
Existing positional initializers remain valid, and `ContextData` and
`ExperimentData` keep their 1.0.0 structured-binding shapes (`auto&
[experiments] = data`, and the 19 released `ExperimentData` members), and
`Assignment` and `ExperimentIndex` are unchanged from 1.1.0 (a type derived from
`ExperimentData` binds every member, so its binding lists the new switchback
fields too); access the new holdout and switchback fields by name. The binary
layout changes, so rebuild your application and every library that includes the
SDK headers against the SDK version you link. Do not mix objects compiled
against different SDK versions.

## Getting Started

Please follow the [installation](#installation) instructions before trying the following code.

### Initialization

This example assumes an Api Key, an Application, and an Environment have been created in the A/B Smartly web console.

#### Recommended: Simple Initialization

```cpp
#include <absmartly/sdk.h>

int main() {
    absmartly::ClientConfig client_config;
    client_config.endpoint = "https://your-company.absmartly.io/v1";
    client_config.api_key = "YOUR_API_KEY";
    client_config.application = "website";
    client_config.environment = "production";
    client_config.application_version = "100204"; // optional, sent as X-Application-Version
    auto sdk = absmartly::SDK::create_simple(client_config);

    absmartly::ContextConfig ctx_config;
    ctx_config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

    auto context = sdk->create_context(ctx_config);
    context->wait_until_ready();

    return 0;
}
```

`application_version` is sent as `X-Application-Version` with every request.
The collector reads it as a whole number, so only 1 to 18 digits are sent
as-is; anything else, such as `"2.4.1"`, or no version, is sent as `0`.

#### Alternative: Using Configuration Objects

For use cases with custom HTTP clients or providers:

```cpp
#include <absmartly/sdk.h>
#include <absmartly/client.h>
#include <absmartly/client_config.h>
#include <absmartly/sdk_config.h>
#include <absmartly/default_http_client.h>

int main() {
    absmartly::ClientConfig client_config;
    client_config.endpoint = "https://your-company.absmartly.io/v1";
    client_config.api_key = "YOUR_API_KEY";
    client_config.application = "website";
    client_config.environment = "production";

    auto http_client = std::make_shared<absmartly::DefaultHTTPClient>();
    auto client = std::make_shared<absmartly::Client>(client_config, http_client);

    absmartly::SDKConfig sdk_config;
    sdk_config.client = client;

    auto sdk = absmartly::SDK::create(sdk_config);

    absmartly::ContextConfig ctx_config;
    ctx_config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

    // Async context creation (fetches data from API)
    auto context = sdk->create_context(ctx_config);
    context->wait_until_ready();

    // Or with pre-fetched data
    auto data_future = sdk->get_context_data();
    auto data = data_future.get();
    auto context2 = sdk->create_context_with(ctx_config, data);

    return 0;
}
```

#### Direct Construction (without SDK wrapper)

```cpp
#include <absmartly/context.h>
#include <absmartly/context_config.h>
#include <absmartly/models.h>
#include <nlohmann/json.hpp>

int main() {
    std::string json_response = fetch_context_data(); // your HTTP client

    absmartly::ContextData data = nlohmann::ordered_json::parse(json_response)
        .get<absmartly::ContextData>();

    absmartly::ContextConfig config;
    config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

    absmartly::Context context(config, data);

    return 0;
}
```

#### With Optional Parameters

```cpp
absmartly::ContextConfig config;
config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};
config.publish_delay = 100;     // delay before publishing in milliseconds
config.refresh_period = 0;      // auto-refresh period (0 = disabled)
config.overrides = {            // pre-set treatment overrides
    {"exp_test_experiment", 1}
};
config.custom_assignments = {   // pre-set custom assignments
    {"exp_another_experiment", 0}
};

absmartly::Context context(config, data);
```

#### With Event Handler

To handle SDK events, provide a custom event handler:

```cpp
#include <absmartly/context_event_logger.h>

class MyEventHandler : public absmartly::ContextEventLogger {
public:
    void handle_event(absmartly::Context& context,
                      const std::string& event_type,
                      const nlohmann::json& data) override {
        if (event_type == "exposure") {
            std::cout << "Exposed to: " << data["name"] << std::endl;
        } else if (event_type == "goal") {
            std::cout << "Goal tracked: " << data["name"] << std::endl;
        }
    }
};

// Pass the event handler as a shared_ptr
auto event_handler = std::make_shared<MyEventHandler>();
absmartly::Context context(config, data, event_handler);
```

**SDK Options (ContextConfig)**

| Config               | Type                              | Required? |   Default   | Description                                                                                                                                                                   |
| :------------------- | :-------------------------------- | :-------: | :---------: | :---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| units                | `std::map<std::string, nlohmann::json>` |  &#9989;  | `{}`        | A map of unit types to unit identifiers, strings or numbers (e.g., `{{"session_id", "abc123"}}`).                                                                                                 |
| publish_delay        | `int`                             |  &#10060; | `-1`        | Delay in milliseconds before publishing events. Use `-1` to publish immediately.                                                                                               |
| refresh_period       | `int`                             |  &#10060; | `0`         | Period in milliseconds for automatic context refresh. Use `0` to disable.                                                                                                      |
| overrides            | `std::map<std::string, int>`      |  &#10060; | `{}`        | Pre-set treatment overrides for experiments.                                                                                                                                   |
| custom_assignments   | `std::map<std::string, int>`      |  &#10060; | `{}`        | Pre-set custom assignments for experiments.                                                                                                                                    |

## Creating a New Context

### Asynchronously (Recommended)

```cpp
absmartly::ClientConfig client_config;
client_config.endpoint = "https://your-company.absmartly.io/v1";
client_config.api_key = "YOUR_API_KEY";
client_config.application = "website";
client_config.environment = "production";
auto sdk = absmartly::SDK::create_simple(client_config);

absmartly::ContextConfig ctx_config;
ctx_config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

auto context = sdk->create_context(ctx_config);
context->wait_until_ready();
```

### Direct Construction

You provide the context data obtained from your HTTP call to the A/B Smartly collector:

```cpp
absmartly::ContextConfig config;
config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

absmartly::ContextData data = nlohmann::ordered_json::parse(json_response)
    .get<absmartly::ContextData>();

absmartly::Context context(config, data);
assert(context.is_ready());
```

### With Pre-fetched Data

Creating a context involves obtaining data from the A/B Smartly event collector. You can avoid repeating the round-trip by re-using previously retrieved data:

```cpp
absmartly::ContextConfig config;
config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};

absmartly::Context context(config, data);

absmartly::ContextConfig another_config;
another_config.units = {{"session_id", "another-session-id"}};

absmartly::Context another_context(another_config, context.data());
assert(another_context.is_ready());
```

### Refreshing the Context with Fresh Experiment Data

For long-running contexts, experiments started after the context was created will not be triggered. Call the `refresh()` method with updated data to incorporate new experiments:

```cpp
// Fetch fresh context data from the collector
absmartly::ContextData fresh_data = nlohmann::ordered_json::parse(fresh_json_response)
    .get<absmartly::ContextData>();

context.refresh(fresh_data);
```

Assignments are sticky across a refresh. A cached assignment is kept while the experiment's id, unit type, iteration, full-on variant and traffic split are unchanged; its audience is re-evaluated only after attributes change. An override is kept while its variant is unchanged. Calling `refresh()` on a context whose data failed to load does nothing (the context stays failed).

### Setting Extra Units

You can add additional units to a context by calling the `set_unit()` or `set_units()` methods. This is useful when a user logs in, and you want to associate the new identity with the context. Note that you cannot override an already set unit type, as that would be a change of identity and will throw an exception. In this case, you must create a new context instead.

```cpp
context.set_unit("db_user_id", "1000013");

context.set_units({
    {"db_user_id", "1000013"}
});
```

## Basic Usage

### Selecting a Treatment

```cpp
if (context.treatment("exp_test_experiment") == 0) {
    // user is in control group (variant 0)
} else {
    // user is in treatment group
}
```

### Treatment Variables

```cpp
nlohmann::json variable = context.variable_value("my_variable", nlohmann::json("default"));
```

Variables can be of any JSON type:

```cpp
nlohmann::json button_color = context.variable_value("button_color", "blue");
nlohmann::json show_banner = context.variable_value("show_banner", false);
nlohmann::json banner_height = context.variable_value("banner_height", 200);
```

#### Shared variable keys

When several experiments define the same variable key, the experiments whose variants define it are checked in ascending experiment id order. The first one the user is in (assigned, overridden or rule-assigned) wins, and only that experiment is exposed. A user who is assigned but outside the traffic split still counts: they get the experiment's control (variant 0) value and are exposed to it. If the winner's assigned variant does not define the key, `variable_value()` and `peek_variable_value()` return your default rather than trying a later experiment. If the user is in none of them, both return your default and no exposure is recorded.

### Peek at Treatment Variants

Although generally not recommended, it is sometimes necessary to peek at a treatment or variable without triggering an exposure. The A/B Smartly SDK provides `peek()` and `peek_variable_value()` methods for that.

```cpp
if (context.peek("exp_test_experiment") == 0) {
    // user is in control group (variant 0)
} else {
    // user is in treatment group
}
```

#### Peeking at Variables

```cpp
nlohmann::json variable = context.peek_variable_value("my_variable", nlohmann::json("default"));
```

### Overriding Treatment Variants

During development, for example, it is useful to force a treatment for an experiment. This can be achieved with the `set_override()` and/or `set_overrides()` methods.

```cpp
context.set_override("exp_test_experiment", 1);

context.set_overrides({
    {"exp_test_experiment", 1},
    {"exp_another_experiment", 0}
});
```

## Advanced

### Context Attributes

```cpp
context.set_attribute("user_agent", "Mozilla/5.0...");

context.set_attributes({
    {"customer_age", "new_customer"},
    {"url", "/products/123"}
});
```

#### System Attributes (`application` / `environment`)

Audiences and assignment-rule conditions are always evaluated with the
`application` and `environment` names from your client configuration. The SDK
injects them into the attribute map it evaluates audiences against, so a filter
such as `{"filter":[{"eq":[{"var":"environment"},{"value":"production"}]}]}`
matches without you setting anything. This is always on; the collector already
attaches both server-side, so nothing extra is added to the publish payload.

System values go in first and your own attributes overlay them, so a value you
set under the same name always wins, even one set after the context was created
(it re-evaluates cached assignments). An empty `application` or `environment`
name is omitted rather than set to `null`/`""`: the key is simply absent from
the evaluation map, so the result is whatever the filter yields for a missing
value (an `eq` equality filter, for example, does not match). `app_version` is
not injected.

When you create a context through `SDK::create_context()` /
`create_context_with()`, these names are always taken from the `ClientConfig`,
the same names the collector receives, for audiences and for assignment rules
(including which environment an environment-scoped rule matches); any
`application` or `environment` on the `ContextConfig` you pass is ignored. Only
when you construct a `Context` directly do you set them on the `ContextConfig`,
and they should match the names your client sends:

```cpp
absmartly::ContextConfig config;
config.units = {{"session_id", "5ebf06d8cb5d8137290c4abb64155584fbdb64d8"}};
config.application = "website";
config.environment = "production";

absmartly::Context context(config, data);
```

### Assignment Rules

Experiments can define assignment rules in the Web Console. They are evaluated
in order, and the first matching rule decides the variant, taking precedence
over audience targeting (including `audienceStrict`), traffic allocation,
full-on and custom assignments. `set_override()` still wins over every rule.

- An `assign` rule gives a fixed variant.
- A `split` rule randomises the unit over its own percentages, e.g. `20/30/50`,
  hashed with the experiment's seed. While the experiment's unit is missing, a
  split rule gives the full-on variant (0 for an experiment that is not
  full-on); once the unit is set the variant is re-randomised, unless it was
  already exposed.

A rule matches when its conditions evaluate to true against the context
attributes (including the `application`/`environment` system attributes above)
and, if it is scoped to environments, the context's environment is one of them.
A rule without conditions always matches, and an empty environments list means
every environment. Environment names are case-sensitive; a context without an
environment never matches an environment-scoped rule.

If the first matching rule's variant is out of range, or its split does not
have one percentage per variant, it is ignored and normal assignment applies;
later rules are not tried. Rules that are malformed in any other way are
skipped. Rule-assigned exposures are flagged `ruleOverride` so the backend can
exclude them from analysis.

### Holdouts

A holdout keeps a share of your units out of a group of experiments, so you can
measure the combined effect of everything the group ships. Holdouts are set up
in the Web Console and arrive with the context data
(`ContextData::holdouts`); each experiment lists the holdouts covering it in
`ExperimentData::holdoutIds`. There is nothing to call: `treatment()`,
`peek()`, `variable_value()` and `peek_variable_value()` apply them.

- The unit is randomised into one of the holdout's arms with the covered
  experiment's unit type. Arm 0 holds the unit out. A holdout with three arms
  (a three-way split) also holds the unit out at arm 1, but only of covered
  experiments that are not full-on; full-on experiments keep their full-on
  variant there. Any other arm leaves the experiment to its normal assignment.
- A unit held out by any one of an experiment's holdouts gets variant 0, and
  the experiment publishes no exposure of its own. A holdout beats audience
  targeting, full-on and custom assignments. `set_override()` and a matching
  assignment rule still win over it.
- For a variable key (see Shared variable keys), a held-out experiment never
  wins over one the unit is assigned to, overridden or rule-assigned in. When
  no candidate wins, the first held-out candidate supplies its control value,
  or your default if its control variant lacks the key.
- The first `treatment()` on a covered experiment also publishes one exposure
  for each covering holdout (its id, name and arm), once per holdout and unit
  type. `variable_value()` does so for every candidate it checks for the key,
  as the Java SDK does, while still exposing only the winning experiment.
  `peek()` and `peek_variable_value()` publish nothing.
- The arm is kept until the holdout's iteration changes; other edits to the
  holdout do not re-randomise the unit.
- Set the unit of each covered experiment's unit type before the first
  `treatment()` or `variable_value()` on it. Without the unit the holdout
  cannot be evaluated, and an experiment already exposed that way keeps its
  decision (so it never publishes a second, conflicting exposure). A `peek()`
  or `peek_variable_value()` before the unit is set is fine: the decision is
  made again once the unit arrives.

Holdout ids are integers on the wire. A holdout id sent as a string (`"11"`)
is ignored here, whereas javascript-sdk coerces it; the Collector never sends
one. Likewise a holdout without a `name` publishes its exposure with an empty
name, where javascript-sdk leaves the name out.

Payloads without holdouts behave exactly as before.

### Containment Operators

`in` and its alias `contains` take the haystack first, then the needle: a list
contains an equal element, a string contains a substring, and an object
contains a key. A null haystack or needle gives no match.

```cpp
// {"contains": [{"var": "tags"}, {"value": "beta"}]} matches tags ["beta", "pro"]
```

### Switchback Experiments

A switchback experiment is randomised over *clusters* and time: a cluster is
the value of a context attribute (a store's region, say), and the cluster's
variant changes on a fixed time grid. Every unit in a cluster sees the same
variant within a period. The SDK serves the same contract as the Collector, so
given the same context data, units, attributes and clock it picks the same
variant and the same exposure unit. Switchbacks arrive with the context data
(`ExperimentData::randomizationType == "switchback"` and the `switchback*`
fields); there is nothing to call.

- `switchbackClusters` maps a unit type to an attribute path, in the served
  order, and that order decides which unit serves. Decode payloads you fetch
  yourself with `nlohmann::ordered_json` (the SDK's own client does), since
  `nlohmann::json` sorts object keys:

  ```cpp
  absmartly::ContextData data = nlohmann::ordered_json::parse(json_response)
      .get<absmartly::ContextData>();
  ```

- For each linked unit type set on the context, in that order, the SDK reads
  the attribute at the path (`/` separates segments, a quoted segment is a
  literal key, an integer segment indexes an array; a `.` anywhere makes the
  path unreadable). Only attributes set with `set_attribute()` are read; the
  latest one set at or before the call wins. The first unit that gives a value
  serves, and the value is the cluster key. A non-empty string is used as-is,
  a JSON integer becomes its base-10 text; every floating-point number
  (`3.0` included), boolean, object, array, empty string and null gives no
  value. Set an integer cluster value as an integer, not a double.
- No linked unit set: the experiment does not apply (variant 0, no exposure).
  No value, two units that disagree, or a value outside
  `switchbackClusterValues`: variant 0 and no exposure; only an override still
  applies.
- Otherwise the precedence is: override, assignment rule (a `split` rule
  randomises the serving unit), strict audience mismatch, full-on, then the
  schedule. Only the schedule needs a period, so an override, a matching rule, a
  strict audience mismatch and full-on apply (and are exposed) at any time. When
  the schedule is reached before `switchbackStartAt`, or with an unservable
  schedule (an anchor that is not hour-aligned, a period that is not positive,
  fewer than two arms), the result is variant 0 with no exposure. A traffic miss
  on the serving unit is recorded as ineligible, then a custom assignment, then
  the draw for the period `floor((now - switchbackStartAt) /
  switchbackPeriodMs)`. Traffic and split-rule buckets use the Collector's
  1/0xffffffff probability scale.
- Holdouts never apply to a switchback.
- A switchback competes for a variable key like any other experiment (see
  Shared variable keys): the first candidate the unit is in wins, and if its
  arm omits the key the default is returned.
- An experiment's exposure is queued once per period, under the serving unit,
  stamped with the time that chose the period. A change that re-queues it in the
  same period queues another exposure (for example, a change to the audience
  result, a matching rule, a custom assignment or full-on). A rule, custom
  assignment or full-on change can give a different arm; a non-strict audience
  change alone keeps the cached arm. The cluster is read once per period, at the
  first read (`peek()` included). **Changing a cluster attribute mid-period is
  not supported:** the arm cached at that first read stays for the rest of the
  period, whether the change comes before the exposure or before a re-queued
  one, and the new value takes effect in the next period. Set cluster attributes
  before the first read of a period. Where the audience decided the arm, a
  refresh that edits the audience so the unit's audience result flips, or
  changes `audienceStrict` for a mismatched unit, re-resolves the current period
  (the variables and a shared key's winner follow the new definition; on such a
  strictness-only change an arm already recorded in the period is not recorded
  again, while an audience result change re-queues it); any other audience or
  `audienceStrict` edit keeps the cached arm and exposes nothing again. An
  unchanged override and a period won by a matching rule keep their arm. A
  refresh that changes the experiment id or iteration, the cluster map, the
  allowed values, the grid or the design starts over, an exposed override
  included; changes to the burn-in, burn-out, carryover and estimand fields do
  not. The exposure and publish payloads carry no new fields, and attributes are
  still published with their timestamps.
- `assign_switchback()` and `switchback_permutation()`
  (`absmartly/switchback.h`) expose the platform's draw.

Payloads without switchbacks behave exactly as before. SDKs that predate this
feature serve a sticky unit assignment for a switchback (or nothing), which does
not match the schedule; upgrade every SDK that serves one.

### Semantic Version Operators

Audience filters and rule conditions can compare versions with `semver_eq`,
`semver_gt`, `semver_gte`, `semver_lt` and `semver_lte`, for example against a
version attribute you set:

```cpp
context.set_attribute("app_version", "2.4.1");
// {"semver_gte": [{"var": "app_version"}, {"value": "2.4.0"}]} matches
```

A leading `v` or `V` and build metadata are ignored, missing parts count as
`0`, numeric parts compare numerically, and a pre-release is lower than its
release (`1.0.0-beta < 1.0.0`). Non-version operands give no match.

### SDK Identification

The SDK sends `X-Agent: absmartly-cpp-sdk/<version>` with every request, so the
backend can report which SDK versions your applications use. The version is
the CMake project version, also available as `absmartly::SDK_VERSION` from
`<absmartly/sdk_version.h>`.

### Compressed Context Downloads

The built-in HTTP clients (`HTTPMode::async` and `HTTPMode::sync`) send
`Accept-Encoding` on the context fetch with every content coding the linked
libcurl can decode, and decode the response. gzip needs libcurl with zlib and
br needs libcurl with brotli; check with `curl-config --features`. A custom
`HTTPClient` decides its own encoding.

### Custom Assignments

```cpp
context.set_custom_assignment("exp_test_experiment", 1);

context.set_custom_assignments({
    {"exp_test_experiment", 1},
    {"exp_another_experiment", 0}
});
```

### Custom Field Values

```cpp
nlohmann::json field_value = context.custom_field_value("exp_test_experiment", "my_field");
std::vector<std::string> field_keys = context.custom_field_keys();
```

### Variable Keys

```cpp
auto keys = context.variable_keys();
// Returns std::map<std::string, std::vector<std::string>>
// mapping variable names to the experiments that define them
```

### Tracking Goals

Goals are created in the A/B Smartly web console.

```cpp
context.track("payment", {
    {"item_count", 1},
    {"total_amount", 1999.99}
});
```

Track a goal without properties:

```cpp
context.track("page_view");
```

### Publishing Pending Data

Sometimes it is necessary to ensure all events have been published to the A/B Smartly collector, before proceeding. You can explicitly call the `publish()` method, which returns a `PublishEvent` containing all pending data on success.

```cpp
absmartly::PublishEvent event = context.publish();
```

The publisher installed by `SDK` sends sequential requests targeting 9 MiB of UTF-8 JSON and 9,000 messages after unit expansion. A single event can use up to 10 MiB including shared attributes. HTTP 413 triggers smaller requests. A rejected event stays pending while other events can proceed. After the first HTTP 413, the publisher makes up to 32 more batch attempts. Two consecutive single-event HTTP 413 responses stop it sooner. Each retry round covers a fixed set of rejected events, so new rejections cannot keep pushing older events back. New events normally go first. If they interrupt an older retry, the next publish starts with the older events.

On partial success, the logger receives a `publish` event for the confirmed events. On failure, `publish()` emits an `error` event and rethrows. A later `publish()` or `finalize()` retries only unconfirmed events. A failed `finalize()` leaves the context open. Publishers supplied by the caller still receive all pending events in one call.

### Finalizing

The `finalize()` method will ensure all events have been published, like `publish()`, and will also "seal" the context. After that, `treatment()`, `peek()`, `variable_value()`, `peek_variable_value()`, `variable_keys()`, the custom field getters, `publish()`, `refresh()`, `track()` and the unit/attribute setters throw a `ContextFinalizedException`. Overrides and custom assignments remain allowed after finalization; `experiments()` also remains available once ready.

```cpp
absmartly::PublishEvent event = context.finalize();
// Send final event to collector
```

### Using RAII for Context Lifetime

In C++, you can use RAII patterns to ensure the context is properly finalized:

```cpp
{
    absmartly::Context context(config, data);

    int treatment = context.treatment("exp_test_experiment");
    // ... use treatment

    context.track("conversion");

    // Publish and send to collector before scope ends
    auto event = context.finalize();
    send_to_collector(nlohmann::json(event).dump());
} // context destroyed here
```

### Custom Event Handler

The A/B Smartly SDK can be instantiated with an event handler. Implement the `ContextEventLogger` interface to receive SDK lifecycle events.

```cpp
class CustomEventHandler : public absmartly::ContextEventLogger {
public:
    void handle_event(absmartly::Context& context,
                      const std::string& event_type,
                      const nlohmann::json& data) override {
        if (event_type == "exposure") {
            std::cout << "Exposed to experiment: " << data["name"] << std::endl;
        } else if (event_type == "goal") {
            std::cout << "Goal tracked: " << data["name"] << std::endl;
        } else if (event_type == "error") {
            std::cerr << "Error: " << data.dump() << std::endl;
        }
    }
};
```

Usage:

```cpp
auto handler = std::make_shared<CustomEventHandler>();
absmartly::Context context(config, data, handler);
```

**Event Types**

| Event      | When                                                       | Data                                   |
| ---------- | ---------------------------------------------------------- | -------------------------------------- |
| `error`    | `Context` receives an error                                | JSON object with error details         |
| `ready`    | `Context` is constructed and ready                         | JSON with experiment list              |
| `refresh`  | `Context::refresh()` method succeeds                       | JSON with updated experiment list      |
| `publish`  | A publish confirms some or all pending events             | Confirmed `PublishEvent` as JSON      |
| `exposure` | `Context::treatment()` succeeds on first exposure          | `Exposure` serialized as JSON          |
| `goal`     | `Context::track()` method succeeds                         | `GoalAchievement` serialized as JSON   |
| `finalize` | `Context::finalize()` method succeeds the first time       | empty JSON                             |

### Exception Types

The SDK defines the following exception types:

| Exception                    | When                                                      |
| ---------------------------- | --------------------------------------------------------- |
| `ContextFinalizedException`  | A method is called on a finalized context ("ABsmartly Context is finalized.") |
| `ContextFinalizingException` | A method is called while `finalize()` is publishing ("ABsmartly Context is finalizing."); derives from `ContextFinalizedException` |
| `ContextNotReadyException`   | A read (`treatment()`, `peek()`, `variable_value()`, `peek_variable_value()`, `variable_keys()`, `experiments()`, custom field getters) or `publish()`/`refresh()` is called while the context data is still loading ("ABsmartly Context is not yet ready.") |

**Breaking change:** reads before the context is ready, and after `finalize()`, now throw (as the JavaScript SDK does) instead of returning `0` or the default value. Call `wait_until_ready()` (or check `is_ready()`) first. A context whose data failed to load is not "not ready": its reads return the defaults.

A `Context` is not thread-safe. Use each instance from one thread at a time, or guard it with your own lock.

An exception thrown by a `ContextEventLogger` is ignored by the SDK; it does not fail the operation that emitted the event.

## About A/B Smartly

**A/B Smartly** is the leading provider of state-of-the-art, on-premises, full-stack experimentation platforms for engineering and product teams that want to confidently deploy features as fast as they can develop them.
A/B Smartly's real-time analytics helps engineering and product teams ensure that new features will improve the customer experience without breaking or degrading performance and/or business metrics.

### Have a look at our growing list of clients and SDKs:
- [Java SDK](https://github.com/absmartly/java-sdk)
- [JavaScript SDK](https://github.com/absmartly/javascript-sdk)
- [PHP SDK](https://github.com/absmartly/php-sdk)
- [Swift SDK](https://github.com/absmartly/swift-sdk)
- [Vue2 SDK](https://github.com/absmartly/vue2-sdk)
- [Vue3 SDK](https://github.com/absmartly/vue3-sdk)
- [React SDK](https://github.com/absmartly/react-sdk)
- [Angular SDK](https://github.com/absmartly/angular-sdk)
- [Python3 SDK](https://github.com/absmartly/python3-sdk)
- [Go SDK](https://github.com/absmartly/go-sdk)
- [Ruby SDK](https://github.com/absmartly/ruby-sdk)
- [.NET SDK](https://github.com/absmartly/dotnet-sdk)
- [C++ SDK](https://github.com/absmartly/cpp-sdk) (this package)
- [Dart SDK](https://github.com/absmartly/dart-sdk)
- [Flutter SDK](https://github.com/absmartly/flutter-sdk)
