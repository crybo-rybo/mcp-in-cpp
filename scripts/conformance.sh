#!/usr/bin/env bash
# Runs the official MCP conformance suite against a built preset for each
# revision with a pinned requirement set (2026-07-28 and 2025-11-25; 2025-06-18
# has no separate requirements file in the pinned suite): in server mode against
# the fixture server, and in client mode against the conformance client, plus
# explicit checks on unscored scenarios we track. It fails on any result a
# baseline (tests/conformance/expected-failures.*.yml) does not expect. The
# results are kept in build/conformance-results.
#
#   scripts/conformance.sh release
#
# It needs Node 22 or newer, and fetches the suite with npx. Set
# MCP_CONFORMANCE_RUNNER to run an installed copy instead.
source "$(dirname "$0")/common.sh"

preset=${1:?a preset that has been built}
fixture="build/$preset/tests/mcp_conformance_fixture"
client="$root/build/$preset/tests/mcp_conformance_client"
here="$root/tests/conformance"
node_major=$(node --version 2>/dev/null | sed -E 's/^v([0-9]+).*/\1/' || true)
if [[ -z "$node_major" || "$node_major" -lt 22 ]]; then
  echo "the conformance suite needs Node 22 or newer on PATH" >&2
  exit 1
fi
suite=@modelcontextprotocol/conformance@0.2.0-alpha.12
port=${MCP_CONFORMANCE_PORT:-3917}
out=${MCP_CONFORMANCE_OUT:-$root/build/conformance-results}
read -r -a runner <<<"${MCP_CONFORMANCE_RUNNER:-npx --yes $suite}"
# The client scenarios a revision runs without scoring them, which the client
# passes all the same, and which therefore must not start to fail.
unscored_client=(json-schema-2020-12-preservation)
# The unscored server scenarios checked explicitly per revision so that passing
# checks cannot silently regress and unimplemented checks stay tracked in the
# baseline.
unscored_server_2026=(
  json-schema-2020-12
  http-header-validation
  http-custom-header-server-validation
)
unscored_server_2025=(
  json-schema-2020-12
  server-session-lifecycle
)

# The runner collapses duplicate check IDs to their worst status, so an allowed
# failing ID can mask regressions in passing checks that share it. Assert that
# each named check is present and SUCCESS in the single fresh checks.json.
require_checks_success() {
  local dir=$1
  shift
  node -e '
    const fs = require("node:fs");
    const path = require("node:path");
    const [dir, ...names] = process.argv.slice(1);
    const files = fs.existsSync(dir)
      ? fs.readdirSync(dir, { withFileTypes: true })
          .filter((d) => d.isDirectory())
          .map((d) => path.join(dir, d.name, "checks.json"))
          .filter((p) => fs.existsSync(p))
      : [];
    if (files.length !== 1) {
      console.error(`expected 1 fresh checks.json in ${dir}, found ${files.length}`);
      process.exit(1);
    }
    const checks = JSON.parse(fs.readFileSync(files[0], "utf8"));
    if (!Array.isArray(checks)) {
      console.error(`expected JSON array in ${files[0]}`);
      process.exit(1);
    }
    for (const name of names) {
      const matched = checks.filter((c) => c.name === name);
      if (matched.length === 0) {
        console.error(`missing required check ${name} in ${files[0]}`);
        process.exit(1);
      }
      const bad = matched.find((c) => c.status !== "SUCCESS");
      if (bad) {
        console.error(`required check ${name} had status ${bad.status} in ${files[0]}`);
        process.exit(1);
      }
    }
  ' "$dir" "$@"
}

"$fixture" "$port" 2>/dev/null &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
for _ in $(seq 100); do
  if curl -s -o /dev/null --max-time 1 "http://localhost:$port/mcp"; then
    break
  fi
  kill -0 "$server"
  sleep 0.1
done

status=0
for revision in 2026-07-28 2025-11-25; do
  baseline="$here/expected-failures.$revision.yml"
  section "conformance $revision: server"
  "${runner[@]}" server --url "http://localhost:$port/mcp" \
    --requirements "$revision" --expected-failures "$baseline" \
    -o "$out/$revision" || status=1
  if [[ "$revision" == "2026-07-28" ]]; then
    unscored_server=("${unscored_server_2026[@]}")
  else
    unscored_server=("${unscored_server_2025[@]}")
  fi
  for scenario in "${unscored_server[@]}"; do
    scenario_out="$out/$revision"
    if [[ "$scenario" == "http-custom-header-server-validation" ]]; then
      scenario_out="$out/$revision/standalone-$scenario"
      rm -rf "$scenario_out"
    fi
    "${runner[@]}" server --url "http://localhost:$port/mcp" \
      --scenario "$scenario" --spec-version "$revision" \
      --expected-failures "$baseline" \
      -o "$scenario_out" || status=1
    if [[ "$scenario" == "http-custom-header-server-validation" ]]; then
      require_checks_success "$scenario_out" \
        ServerLiteralMissingBase64Prefix \
        ServerLiteralMissingBase64Suffix || status=1
    fi
  done
  end_section
  section "conformance $revision: client"
  "${runner[@]}" client --command "$client" \
    --requirements "$revision" --expected-failures "$baseline" \
    -o "$out/client-$revision" || status=1
  for scenario in "${unscored_client[@]}"; do
    "${runner[@]}" client --command "$client" --scenario "$scenario" \
      --spec-version "$revision" --expected-failures "$baseline" \
      -o "$out/client-$revision" || status=1
  done
  end_section
done
exit "$status"
