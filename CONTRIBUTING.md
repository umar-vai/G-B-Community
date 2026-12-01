# Contributing to G&B Community

Maintainer: [@umar-vai](https://github.com/umar-vai). This repository contains the product; the separate gb-tdesktop repository is a desktop fork.

Report reproducible bugs in [Issues](https://github.com/umar-vai/G-B-Community/issues); for private security reports use [SECURITY.md](SECURITY.md). Search existing issues first. Contributions should be focused, original or correctly attributed, and GPL-compatible. The [code of conduct](CODE_OF_CONDUCT.md) applies.

1. Fork the repository and create a working branch from main. Clone with submodules where needed.
2. Read [architecture](docs/architecture.md), the existing component instructions and [release gates](docs/release-safety.md).
3. Use synthetic or owned files, isolated test profiles, local services and test credentials. Never run remote migrations or publish an update from a contribution branch.
4. Run relevant checks and record exact commands, platform, expected/actual results, and checks not run.
5. Submit a PR to main. Explain the problem, changes, risk, upstream origin and rollback. AI-assisted work must be reviewed and understood by its author; disclose material assistance.

Do not bump the desktop version, publish releases, deploy, or change secrets merely to test a fix. Maintainers may decline low-quality, duplicate or automated contributions. Useful contributions include accessibility improvements, reproducible download/transfer fixes, test coverage, permissions review and clearer build instructions. Do not send unsolicited bulk PRs.

## Component checks

- Backend: from backend, npm ci and npm run check; use local Wrangler/D1 for runtime tests.
- Web: from web, npm ci and npm run check; see web/README.md for test-build credentials and limitations.
- Transfer engine: from p2pd, go test ./... using the version in go.mod.
- Desktop: review the desktop workflow and use an isolated Windows environment with its own profile and test API credentials; do not install or publish over a user's working app.
