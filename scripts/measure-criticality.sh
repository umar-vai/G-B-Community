#!/usr/bin/env bash
# Read-only OpenSSF measurement; no repository modifications or deploys.
set -euo pipefail
command -v go >/dev/null
if [[ -z "${GITHUB_AUTH_TOKEN:-}" && -z "${GITHUB_TOKEN:-}" && -z "${GH_TOKEN:-}" && -z "${GH_AUTH_TOKEN:-}" ]]; then
  command -v gh >/dev/null
  GITHUB_AUTH_TOKEN="$(gh auth token)"
  export GITHUB_AUTH_TOKEN
fi
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
GOBIN="$tmp" go install github.com/ossf/criticality_score/v2/cmd/criticality_score@v2.0.4
go version -m "$tmp/criticality_score" >&2
out="${1:-gb-criticality.json}"
if [[ -e "$out" ]]; then
  echo "Refusing to overwrite existing report: $out" >&2
  exit 1
fi
"$tmp/criticality_score" -depsdev-disable -format json -out "$tmp/report.json" https://github.com/umar-vai/G-B-Community
python3 -m json.tool "$tmp/report.json" >/dev/null
# noclobber also guards a competing creation after the earlier check.
(set -o noclobber; cat "$tmp/report.json" > "$out")
echo "Report: $out (deps.dev disabled)" >&2
