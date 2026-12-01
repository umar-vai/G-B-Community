# OpenSSF Criticality Score

This is the canonical project to measure: https://github.com/umar-vai/G-B-Community. Measure the desktop fork separately, if useful, and disclose inherited upstream activity. Do not add the scores together.

Baseline 2026-12-01: public non-fork repository created 2026-11-29; GPL-3.0, main branch, 0 stars and forks, Issues enabled, Discussions disabled, no GitHub Releases. Independent adoption and dependent counts have not been established. Official Criticality Score has not yet been verified.

Run the [OpenSSF CLI](https://github.com/ossf/criticality_score) on a network-connected machine with authenticated GitHub CLI and Go:

```sh
bash scripts/measure-criticality.sh
```

The script pins OpenSSF v2.0.4, uses the default scoring configuration and disables the optional Google Cloud deps.dev lookup (disclose that limitation). It does not modify the project or deploy anything. For a full measurement, configure authorized Google Cloud credentials and rerun the official CLI without that flag. Preserve raw JSON, date, tool version and coverage; never publish authentication tokens.

Anthropic's [OSS program terms](https://www.anthropic.com/claude-for-oss-terms) list 0.4 as one criterion, not a guarantee of acceptance. The OpenSSF Criticality Score is not the OpenSSF Scorecard security rating. Documentation improves maintainability but does not establish criticality. Never fabricate activity, treat upstream popularity as independent adoption, or submit a score that was not measured.
