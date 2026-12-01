# OpenSSF Criticality Score

This is the canonical project to measure: https://github.com/umar-vai/G-B-Community. Measure the desktop fork separately, if useful, and disclose inherited upstream activity. Do not add the scores together.

Baseline 2026-12-01: public non-fork repository created 2026-11-29; GPL-3.0, main branch, 0 stars and forks, Issues enabled, Discussions disabled, no GitHub Releases. Independent adoption and dependent counts have not been established. Official OpenSSF v2.0.4 run on 2026-12-01 returned `default_score: 0.11180` (GitHub signals only, optional deps.dev lookup disabled). This is below 0.4. [Successful Actions run](https://github.com/umar-vai/G-B-Community/actions/runs/46693094070). The raw output recorded one contributor, 0.08 commit frequency, zero recent releases, closed or updated issues, GitHub mentions and contributor organizations. Repository age in months was zero. This is not evidence of full dependency coverage or program eligibility.

The [read-only Actions workflow](../.github/workflows/criticality.yml) can also be manually dispatched from the repository Actions tab. It has no deployment or publication step.

Run the [OpenSSF CLI](https://github.com/ossf/criticality_score) on a network-connected machine with authenticated GitHub CLI and Go:

```sh
bash scripts/measure-criticality.sh
```

The script pins OpenSSF v2.0.4, uses the default scoring configuration and disables the optional Google Cloud deps.dev lookup (disclose that limitation). It does not modify the project or deploy anything. For a full measurement, configure authorized Google Cloud credentials and rerun the official CLI without that flag. Preserve raw JSON, date, tool version and coverage; never publish authentication tokens.

Anthropic's [OSS program terms](https://www.anthropic.com/claude-for-oss-terms) list 0.4 as one criterion, not a guarantee of acceptance. The OpenSSF Criticality Score is not the OpenSSF Scorecard security rating. Documentation improves maintainability but does not establish criticality. Never fabricate activity, treat upstream popularity as independent adoption, or submit a score that was not measured.
