# OpenSSF Criticality Score

This is the canonical project to measure: https://github.com/umar-vai/G-B-Community. Measure the desktop fork separately, if useful, and disclose inherited upstream activity. Do not add the scores together.

Baseline 2026-12-01: public non-fork repository created 2026-11-29; GPL-3.0, main branch, 0 stars and forks, Issues enabled, Discussions disabled, no GitHub Releases. Independent adoption and dependent counts have not been established. Official OpenSSF v2.0.4 run on 2026-12-01 returned `default_score: 0.11180` (GitHub signals only, optional deps.dev lookup disabled). This is below 0.4. [Successful Actions run](https://github.com/umar-vai/G-B-Community/actions/runs/46693094070). The raw output recorded one contributor, 0.08 commit frequency, zero recent releases, closed or updated issues, GitHub mentions and contributor organizations. Repository age in months was zero. This is not evidence of full dependency coverage or program eligibility.

Follow-up 2026-12-01: the same v2.0.4 GitHub-only measurement returned `0.11593` (+0.00413 over baseline). It recorded one contributor, 0.10 commit frequency, one updated issue, zero recent releases, zero GitHub mentions and zero contributor organizations. The dependency lookup remained disabled, and the 0.4 threshold and independent adoption remain open. [Raw measurement in Actions logs](https://github.com/umar-vai/G-B-Community/actions/runs/46704058304).

The [read-only Actions workflow](../.github/workflows/criticality.yml) can also be manually dispatched from the repository Actions tab. It has no deployment or publication step.

Run the [OpenSSF CLI](https://github.com/ossf/criticality_score) on a network-connected machine with authenticated GitHub CLI and Go:

```sh
bash scripts/measure-criticality.sh
```

The script pins OpenSSF v2.0.4, uses the default scoring configuration and disables the optional Google Cloud deps.dev lookup (disclose that limitation). It does not modify the project or deploy anything. For a full measurement, configure authorized Google Cloud credentials and rerun the official CLI without that flag. Preserve raw JSON, date, tool version and coverage; never publish authentication tokens.

Anthropic's [OSS program terms](https://www.anthropic.com/claude-for-oss-terms) list 0.4 as one criterion, not a guarantee of acceptance. The OpenSSF Criticality Score is not the OpenSSF Scorecard security rating. Documentation improves maintainability but does not establish criticality. Never fabricate activity, treat upstream popularity as independent adoption, or submit a score that was not measured.

## Tracking progress

After substantive releases or independently verifiable adoption, rerun the official score under the same configuration and record the raw artifact. Track independent contributors, shipped releases and downstream integrations with dates and links. Keep source history, runtime validations and self-reported usage separate. The 0.4 threshold stays pending until a measured result meets it.

## Maintainer checklist

The following 20 work items group the repository readiness tasks by owner responsibility. Recheck GitHub settings before marking them complete if you are working from a fork.

| Area | Work item | State |
|---|---|---|
| Repository management | Set the description, homepage and topics | Verified on the canonical GitHub repository |
| Repository management | Enable GitHub Discussions | Verified |
| Repository management | Enable private vulnerability reporting | Verified |
| Repository management | Protect main against deletion and force pushes without interrupting deployment | GitHub requested owner reauthentication at save |
| Repository management | Document maintainer and reviewer workflow | CONTRIBUTING |
| Developer experience | Provide a quick start | Developer quick start |
| Developer experience | Document build entry points and prerequisites | Architecture, quick start and CI |
| Developer experience | Provide actionable issue and PR templates | Existing templates and updated bug form |
| Developer experience | Run a standalone engine check on PRs | Transfer engine workflow |
| Developer experience | Document LAN troubleshooting and the SDK/CLI handoff | LAN transfer validation |
| Security and readability | Publish the reporting policy | SECURITY |
| Security and readability | Document release safety and rollback | Release safety |
| Security and readability | Keep LAN rules app-, port- and subnet-scoped | Transfer engine and Windows helper code |
| Security and readability | Document code ownership and third-party provenance | Architecture and CONTRIBUTING |
| Security and readability | Verify Windows build/runtime and privacy-sensitive changes | Engine checks and a two-PC Windows acceptance matrix |
| Public distribution | Maintain a link to the official installer | README and official download page |
| Public distribution | Publish a source-tagged GitHub release | Pending verified Windows candidate |
| Public distribution | Provide installer SHA-256 and release notes | CI generates SHA-256 for the candidate installer; public release pending |
| Public distribution | Document supported software and keep a changelog | Changelog and release safety; confirm platform details against the release |
| Public distribution | Collect independent adoption evidence and remeasure | Pending evidence and a new official score |
