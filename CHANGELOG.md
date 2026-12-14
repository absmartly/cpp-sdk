# Changelog

## 1.3.0 (unreleased)

### Added

- `absmartly::utf8_bytes(const std::string&)` in `absmartly/hashing.h`: the
  UTF-8 bytes `hash_unit` hashes, matching the other SDKs' `utf8Bytes` helper.
  Additive; no existing signature changes.

### Fixed

- The context fetch (`GET <endpoint>/context`) now asks for a compressed
  response and decodes it, with both `DefaultHTTPClient` (`HTTPMode::sync`) and
  `AsyncHTTPClient` (`HTTPMode::async`, the default). The request sends
  `Accept-Encoding` with every coding the linked libcurl decodes (gzip and
  deflate with zlib, br with brotli, zstd with zstd; for example
  `deflate, gzip, br, zstd`), and libcurl decodes the matching
  `Content-Encoding`. Until now no `Accept-Encoding` was sent, so the
  Collector returned the full uncompressed context (about 1.5 MB on a
  441-experiment tenant against about 420 KB as gzip and 321 KB as br), and a
  proxy that compressed anyway made the context load as failed. Responses
  without `Content-Encoding` load exactly as before. Who is affected: every
  application using the SDK's built-in HTTP clients (smaller, faster context
  downloads). Applications that supply their own `HTTPClient` see no change.
  No new dependency: br is decoded only when the system libcurl was built with
  brotli (Debian/Ubuntu `libcurl4`, Fedora and Homebrew curl are); otherwise
  br is simply not advertised.

### Changed

- `DefaultHTTPClient::get` and `AsyncHTTPClient::get` now send
  `Accept-Encoding` and return the decoded body (see Fixed); the SDK uses
  `get()` only for the context fetch. A `get()` whose headers include its own
  `Accept-Encoding` or a `Range` is sent and returned exactly as in 1.2.0 (the
  encoded bytes, so a byte range of a compressed body stays the requested
  slice). Code that calls `get()` directly without those headers and
  decompressed the response itself must stop doing so. `put()` and `post()`
  (publish) are unchanged.
- With the built-in clients, a context response whose `Content-Encoding`
  libcurl cannot decode (an unknown coding such as `compress`, or a body
  labelled `gzip` that is not gzip) is no longer parsed as-is: on context
  creation the context loads as failed, and an explicit `refresh()` throws
  and keeps the previous context data. Affects only servers or proxies that mislabel the body;
  the Collector sends identity, gzip, br or zstd.
- `X-Agent` is now `absmartly-cpp-sdk/1.3.0`; update export/dashboard `agent`
  filters that match the old exact `absmartly-cpp-sdk/1.2.0` value.

## 1.2.0 (2026-12-10)

### Added

- Switchback experiments (R33, cluster-defined), ported from java-sdk#15. New
  `ExperimentData` fields, appended last and empty by default:
  `randomizationType`, `switchbackClusters` (an `nlohmann::ordered_json`, so the
  served unit type order is kept), `switchbackClusterValues`,
  `switchbackStartAt`, `switchbackPeriodMs`, `switchbackCarryoverDurationMs`,
  `switchbackBurnInDurationMs`, `switchbackBurnOutDurationMs`,
  `switchbackDesignType` and `switchbackEstimand`; `from_json`/`to_json`
  overloads for `nlohmann::ordered_json` on `ExperimentData` and `ContextData`;
  and `assign_switchback()`/`switchback_permutation()` in
  `absmartly/switchback.h`, pinned by the platform golden vectors. A switchback
  serves the variant of the cluster its linked units' attribute selects in the
  current period. Its exposure is queued once per period under the serving
  unit, and again only when a change re-queues it (for example an audience,
  rule, custom or full-on change). Holdouts never apply to a switchback, and
  it competes for a shared variable key like any other experiment. A
  switchback's traffic and split-rule buckets use java-sdk's and the
  Collector's 1/0xffffffff scale, so a unit whose hash lands exactly on a
  bucket boundary is placed as the Collector places it; unit experiments keep
  their released scale. Payloads without switchbacks assign and publish
  exactly as in 1.1.0.
- The SDK's client preserves cluster-map order even when its member name is
  Unicode-escaped. Ordinary payloads still use a single JSON parse.

### Changed

- `X-Agent` is now `absmartly-cpp-sdk/1.2.0`; update export/dashboard `agent`
  filters that match the old exact `absmartly-cpp-sdk/1.1.0` value.

### Notes

- Custom `ContextDataProvider` implementations and direct `ContextData`
  construction should decode payloads that may contain switchbacks with
  `nlohmann::ordered_json`. `nlohmann::json` sorts object keys, which changes a
  multi-source `switchbackClusters` order and therefore its serving unit.
- A JSON integer attribute value keys a switchback cluster by its decimal text,
  and every floating-point value (`3.0` included) gives no cluster, as in
  java-sdk and the Collector. Since `nlohmann::json` keeps `3` and `3.0` apart,
  no rounding applies here (unlike javascript-sdk, which cannot tell them
  apart).
- A switchback exposure is stamped with the clock reading of the call that
  exposes it, which is also the reading that chose its period, as in java-sdk;
  unit experiments are still stamped when the exposure is queued.
- Changing a switchback cluster attribute mid-period is not supported, as in
  java-sdk and the Collector: the arm cached at the period's first read stays
  for that period, before the exposure or a re-queued one, and the new value
  applies from the next period. Set cluster attributes before the first read.
- A refresh that changes or removes the audience so that the unit's audience
  result flips re-resolves a cached switchback for the current period (java-sdk
  keeps it until the period ends). A refresh that changes only `audienceStrict`
  re-resolves it where the unit mismatches the audience, so the served variables
  and a shared variable key's winner follow the new definition; an arm already
  recorded in the period is not recorded again, however often the strictness
  flips (for example a mismatched unit already drawing control, a traffic miss,
  before the anchor, or a custom assignment of control), while a silent control
  before the anchor recorded nothing and a strict mismatch then records its
  first exposure. This applies only where the audience decided the arm: an
  unchanged override, a period won by a matching rule and a unit that matches
  the audience keep their cached arm, and such an edit exposes nothing again.
  The unit-experiment cache behaves as in 1.1.0.
- 1.1.0 source keeps compiling: `ContextData` and `ExperimentData` keep their
  released structured-binding shapes (1 and 19 elements), `Assignment` and
  `ExperimentIndex` are unchanged from 1.1.0 (the switchback state lives inside
  `Context`), positional initializers still bind every released member in order,
  and braced `from_json({...}, model)` calls still select the `nlohmann::json`
  overload (the `ordered_json` decoders are constrained templates). Reach the
  switchback fields by name. As in 1.1.0, a type derived from `ExperimentData`
  has no such shape: a structured binding of it binds every member, so it must
  now list the 10 new switchback fields too (31 names instead of 21); code using
  `ExperimentData` itself keeps its 19-element shape. The new fields grow
  `ExperimentData` (384 to 608 bytes with GCC 15.2) and the `Context` layout;
  rebuild everything that includes the SDK headers when upgrading.
- Without a switchback in the payload, reads take the 1.1.0 code path; the only
  addition on a cached read is one null check. Measured with GCC 15.2 on
  aarch64, Release, 50 experiments, median of 9 interleaved runs (1.1.0 vs
  1.2.0): cached `treatment()` 51.7 vs 52.6 ns, cached `peek()` 51.0 vs 52.1 ns
  (51.5 vs 51.6 ns and 51.2 vs 51.6 ns with functions aligned to 64 bytes, so
  the difference is within code-placement noise), cached `variable_value()` 71.0
  vs 70.4 ns, first `treatment()` of an experiment 2,161 vs 2,189 ns, first
  `peek()` 298 vs 297 ns. Copying the larger `ExperimentData` makes constructing
  a `Context` about 3% slower (83.9 to 86.5 us) and `refresh()` about 3% slower
  (81.3 to 83.5 us). Decoding an ordinary payload is slower too: converting 50
  experiments from `nlohmann::json` to `ContextData` takes 77.4 instead of 66.1
  us (about 3.5 us for the larger model, the rest for the two key lookups that
  skip the switchback fields of an ordinary experiment). With a switchback in
  the same payload, unit-experiment reads are unchanged too (they add only a
  check of the experiment's randomization type, no lookup; 50 unit experiments
  plus one switchback, median of 11 runs: cached `treatment()` 53.1 vs 51.3 ns,
  `peek()` 50.4 vs 51.7 ns, within code placement). A cached switchback read
  costs about 5 ns more than in the 1.2.0 development branch (82.6 vs 77.1 ns)
  because its metadata now lives inside `Context`, which keeps `Assignment` and
  `ExperimentIndex` at their 1.1.0 layout.

## 1.1.0 (2026-12-01)

### Added

- Holdouts (`ContextData::holdouts`, `HoldoutData`, `ExperimentData::holdoutIds`
  and `ExperimentData::holdoutType`, all new fields appended last and empty by
  default). An experiment covered by a holdout that holds the unit out
  (arm 0, or arm 1 of a three-arm holdout for an experiment that is not
  full-on) returns variant 0 with control variables and publishes no exposure
  of its own; each covering holdout publishes one ordinary exposure per unit
  type. Overrides and matching assignment rules win over a holdout. Payloads
  without holdouts assign and publish exactly as before. A holdout arm is
  chosen with javascript-sdk's probability scale, so a unit whose hash lands
  exactly on a split boundary gets the same arm in every SDK. Ports
  javascript-sdk#65 and java-sdk#12.
- Shared variable keys with holdouts, as in java-sdk: a held-out candidate
  never wins a key over a candidate the unit is in; when no candidate wins, the
  first held-out candidate supplies its control value (or the caller default
  if its variant lacks the key). `variable_value()` publishes the holdout
  exposures of every candidate it checks, and the winner's own exposure only
  when the winner is not held out. `peek_variable_value()` publishes nothing.
- `contains` operator, an alias of `in`, so the app can start sending
  `contains`. The C++ evaluator has registered `contains` as the same
  operator as `in` (haystack first, then needle) since 1.0.0; 1.1.0 documents
  it and tests every `in` case through both names. `in` is unchanged.
- `ClientConfig::application_version`: the application version sent as
  `X-Application-Version`. A whole number of 1 to 18 digits is sent as-is;
  anything else (such as `2.4.1`) is sent as `0`, as in java-sdk and
  javascript-sdk. `ClientConfig` keeps its 1.0.0 four-element
  structured-binding shape.

### Fixed

- **`X-Application-Version` was always `0`.** Every 1.0.x client sent
  `X-Application-Version: 0` on context fetches and publishes, and there was no
  option to set it, so the collector could not attribute events to an
  application version. This affects every C++ SDK user who reports on or
  targets application versions; set `ClientConfig::application_version` to
  send yours. Clients that leave it empty still send `0`.

### Notes

- New fields grow the public model and `Context` layouts; rebuild everything
  that includes the SDK headers when upgrading (see Installed Package in the
  README). `ContextData` and `ExperimentData` keep their 1.0.0
  structured-binding shapes (1 and 19 elements); reach `holdouts`,
  `holdoutIds` and `holdoutType` by name. A type derived from either one has
  no such shape: a structured binding of it now binds every member (2 and 21
  names). The same holds for `ClientConfig` (4 elements; `application_version`
  by name). Code that aggregate-initializes `ExperimentData`, `ContextData` or
  `ClientConfig` positionally still compiles, but `-Wextra` reports the
  appended fields as missing initializers.

- Cached reads cost the same as in 1.0.1 or less. Measured with GCC 15.2 on
  aarch64 with 50 experiments and no holdouts, other paths are slower: the
  first resolution of each experiment by about 2-3% (first `peek()` 295 to
  304 ns, first `treatment()` 2,168 to 2,184 ns, with the same allocation
  count), partly from the 24-byte larger cached assignment and partly from
  the holdout checks; and `refresh()` by about 12% (112 to 126 us, 151 more
  allocations), because it copies the new payload into fresh storage before
  installing it (see below).

- `refresh()` copies and indexes the new payload before installing it, so a
  `std::bad_alloc` while doing so leaves the previous data installed and
  readable. As in 1.0.1, an allocation failure inside a nlohmann/json
  destructor during that copy still terminates the process.

- All exposures of one `treatment()` call on a covered experiment, and of one
  `variable_value()` call (its holdouts' and the winner's), are queued before
  the event logger sees the first of them, so a logger that calls `finalize()`
  or `publish()` from that callback sends them all, as javascript-sdk 1.14
  does.

## 1.0.1 (2026-11-27)

### Fixed

- **Shared variable keys exposed experiments the user never saw.** When two or
  more experiments define the same variable key, `variable_value()` queued an
  exposure for every candidate it visited on the way to the winner, including
  experiments the unit was not in (a strict audience mismatch, no unit for the
  experiment's unit type) and experiments that ended on the caller default.
  Those users were recorded in experiments that never affected them. Both
  `variable_value()` and `peek_variable_value()` could also return a value from
  a later experiment when the winner's assigned arm did not define the key, so
  the arm a user got decided which experiment they were counted in. This
  affects anyone with two or more running experiments that share a variable
  key. The rule now applied, matching the Java SDK: the candidates are the
  experiments whose variants define the key, by experiment id ascending; the
  winner is the first one the unit is assigned to (including a unit outside the
  traffic split, which gets the control value), overridden into or
  rule-assigned to; if the winner's variant does not define the key the caller
  default is returned and no later experiment is tried; if no candidate
  qualifies the default is returned. Only the winner is exposed, and
  `peek_variable_value()` exposes nothing. This replaces the earlier rule
  (shared with the JavaScript SDK) of exposing every candidate checked and
  falling through to a later experiment when the key was missing.

  This also applies when only one experiment defines the key: a unit that is
  not in it (a strict audience mismatch, or no unit for its unit type) gets the
  default and is no longer exposed by `variable_value()`, so exposure counts
  for such experiments can drop. `treatment()` still exposes it. An override to
  a variant the experiment does not have now makes that experiment the winner
  with the default value and an exposure, instead of falling through to a
  later experiment's value. An override set before its experiment is loaded
  now binds to that experiment once a refresh brings it in, so the value and
  the exposure (id, unit type) come from the loaded experiment, whatever its
  id; if it was already exposed before the refresh, it is exposed once more
  with that data. An override already bound to an experiment that leaves and
  returns unchanged is not exposed again. `variable_value()` and `treatment()`
  return the value and variant they exposed even when an exposure event
  handler changes overrides or refreshes the context.

## 1.0.0 (2026-11-16)

### Added

- Ordered assignment rules (`ExperimentData::assignmentRules`). The first
  matching rule decides the variant, taking precedence over audience targeting,
  `audienceStrict`, traffic allocation, full-on and custom assignments; only
  `set_override()` beats it. An `assign` rule gives a fixed variant and a
  `split` rule (`"20/30/50"`) randomises the unit with the experiment's seed.
  Rules can be scoped to environments, and rule-assigned exposures carry
  `ruleOverride: true` so the backend can exclude them from analysis. If the
  first matching rule's variant is out of range, or its split does not have one
  percentage per variant, normal assignment applies and later rules are not
  tried. Ports javascript-sdk#66 and java-sdk#17.
  An `assignmentRules` value that is not a JSON object means no rules for that
  experiment, without an `error` event (JS and Java only log it).
- `ContextConfig::application` / `environment`, the system attribute names for
  a `Context` constructed directly. `SDK::create_context()` /
  `create_context_with()` always set them from the client config, the names the
  collector scopes by.
- `semver_eq`, `semver_gt`, `semver_gte`, `semver_lt` and `semver_lte` operators
  for audience filters and rule conditions.
- `<absmartly/sdk_version.h>`, generated from the CMake project version
  (`SDK_NAME`, `SDK_VERSION`, `SDK_AGENT`).
- CMake install/export (`find_package(absmartly-sdk)`, target
  `absmartly::absmartly-sdk`), CPack `.tar.gz`/`.zip` archives, and a release
  workflow that builds, tests and attaches them to a GitHub release on `v*`
  tags. The install and package rules are generated only when the SDK is the
  top-level project (option `ABSMARTLY_INSTALL`), so a project that embeds it
  with `FetchContent`/`add_subdirectory` keeps its own install tree and CPack
  configuration.

### Fixed

- A matching rule that won over a different custom assignment was treated as
  stale and rebuilt (re-queuing its exposure) on every `treatment()` call.

### Changed

- `X-Agent` is now `absmartly-cpp-sdk/<version>` (was `absmartly-cpp-sdk`).
  This changes the `agent` value recorded for your requests, and so the agent
  column in data exports. A build that compiles the sources without CMake has
  no generated version header and keeps sending `absmartly-cpp-sdk`.

- Audiences and assignment-rule conditions are now always evaluated with the
  `application` and `environment` names from the client configuration. The SDK
  injects them into the attribute map it evaluates audiences against (system
  values first, with any user-set attribute of the same name taking
  precedence), skipping either key when its name is empty. This is always on,
  with no opt-out, matching the behaviour the collector already applies
  server-side.

  **This changes assignment for running experiments.** A unit whose experiment
  has Audience enforced (`audienceStrict`) and an `environment` or `application`
  condition currently gets variant 0, because the SDK never put those values in
  the evaluation map and the missing attribute failed the filter. Those
  experiments are broken today. After upgrading, such a unit is randomised
  normally.

  Experiments with a **non-strict** audience on `environment` or `application`
  keep their variants (the audience never affected their assignment), but their
  exposures stop being flagged `audienceMismatch` when the names match.

- `app_version` / `application_version` is not injected as an evaluation
  attribute. A filter on `app_version` does not match even when an application
  version is configured. (The C++ SDK never added it to the evaluation map or
  the publish payload, so no payload changes result from this.)

### Notes

- Nothing new is added to the publish payload: `application` and `environment`
  are evaluation-only here, since the collector already attaches both to every
  exposure server-side. User-set attributes continue to be published as before.
