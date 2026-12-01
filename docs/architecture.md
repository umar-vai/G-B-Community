# Architecture and source provenance

G&B Community is an unofficial application, not affiliated with Telegram. The canonical public source repository is [G-B-Community](https://github.com/umar-vai/G-B-Community); [gb-tdesktop](https://github.com/umar-vai/gb-tdesktop/tree/gb) is a separately maintained desktop fork. The latter's [provenance notes](https://github.com/umar-vai/gb-tdesktop/blob/gb/docs/gb-architecture.md) identify six original desktop feature commits as of 2026-12-01. Do not count inherited upstream history as G&B contributions.

| Component | Path | Role |
|---|---|---|
| Desktop | [desktop](../desktop) | C++/Qt fork of Telegram Desktop; G&B modules under Telegram/SourceFiles/gb |
| Transfer | [p2pd](../p2pd) | Go file transfer engine |
| Backend | [backend](../backend) | Cloudflare Worker, D1, R2 |
| Web | [web](../web/README.md) | Telegram Web A fork with G&B adaptations |
| Installer | [installer](../installer) | Windows installer and update publication |
| Website | [site](../site) | Project website and downloads |
| Design | [design](../design) | Branding and design sources |

Retain GPLv3, upstream legal notices, and dependency licenses. See [desktop legal notices](../desktop/LEGAL) and [web upstream README](../web/README.upstream.md). Verify redistribution obligations for bundled engines, submodules and other dependencies.

## Build entry points

Clone recursively with Git. The [desktop CI definition](../.github/workflows/desktop.yml) documents Windows SDK/MSVC, third-party libraries, CMake, Go engine and installer. It is also a publication pipeline, not a sandbox; use isolated test builds with production publishing disabled. The backend, web and site workflow files specify the Node toolchains and checks. See [CONTRIBUTING.md](../CONTRIBUTING.md).

## Data and deployment boundaries

The desktop and web messaging clients use Telegram services. G&B's feed backend and local transfer engine are separate components. Do not claim end-to-end encryption or security properties not established by a review. Web builds expose their configured API identifier/hash in client JavaScript; never publish test builds or credentials accidentally. Do not commit keys, tokens or real user data. Cloudflare production deployments and the desktop signed updater require explicit release gates.
