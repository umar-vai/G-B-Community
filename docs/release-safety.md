# Release safety and validation

Baseline: 2026-12-01, main c29e96bf10f00a781f00f790f93924c8e1ad260f. Website and Web app checks passed at this commit; Backend passed at d793a3c80633daaedcc5984a861426f01fa62351. Desktop [run 46291118479](https://github.com/umar-vai/G-B-Community/actions/runs/46291118479) failed before application compilation in Libraries: Breakpad cannot locate atlbase.h and atlcomcli.h (MSVC 14.44 ATL). Build app and Publish update were skipped. No runtime crash is established by that log. The public repository had no GitHub Releases at audit time; website-distributed versions are separate and not verified here.

## ATL validation (2026-12-01)

The [Windows 2025 probe](https://github.com/umar-vai/G-B-Community/actions/runs/46693277628) reproduced the missing `atlbase.h` error; that runner resolves to the VS 2026 image. The [Windows 2022 probe](https://github.com/umar-vai/G-B-Community/actions/runs/46693464972) passed a compiler syntax check including both required ATL headers using v143 14.44 and SDK 10.0.26100.0. This verifies the immediate missing-header prerequisite only, not the full desktop build. The candidate CI change is isolated on `ci/gb-windows-atl-validation`; production build and release workflow remain unchanged pending full validation.

## Non-production validation

- Create a branch from the exact current main commit; record the baseline and relevant artifact/source version. Never force push or overwrite a user's local work.
- Run the relevant checks with synthetic data, separate profiles and test credentials. Do not deploy from the validation branch, use production tokens, or run remote D1 migrations.
- Windows: check the SDK/toolset and matching ATL headers before library preparation; test compilation, Go tests, startup, installer install/uninstall, upgrade with test data, messaging, downloads, transfers, feed, Drive and updater integrity.
- Backend: type check and exercise local migrations, authentication and isolation with synthetic accounts. Web: type checks, linters, test build and UI smoke. Site: syntax and local route checks.
- Record failures and skipped tests. Do not treat a source-only audit, a successful compile, or a 20-second startup smoke as complete runtime QA.

## Publication gate

The existing desktop pipeline can publish an update from main if the version is newer and production credentials exist. Do not raise kVersion until validation passes. Main changes under backend/site/web may deploy automatically; review migration compatibility, backups and rollback before merging. Verify the current production version and available prior artifact before any release. Publish only when tested source, checksums, source availability and signing evidence match.

If a gate fails, retain the current published build. If a regression appears after a release, stop further publishing, preserve diagnostic evidence without secrets, and use the established rollback procedure after verifying the old artifact and data compatibility. Do not blindly lower the monotonic updater version or roll back D1 schema. Record the incident and fix separately.

Documentation-only changes outside the existing deployment path filters do not intentionally trigger these pipelines. Verify the commit diff and Actions history after changes.

## Public release record

After verifying the signed update and installer, associate the release with the exact source tag. Publish the tested Windows installer, its SHA-256 checksum, platform requirements, release notes and source links together. Preserve the prior verified download for rollback. Do not link Actions artifacts with short retention as canonical downloads.

For LAN and chat changes, use the [two-PC acceptance test](lan-transfer-validation.md) before publishing.
