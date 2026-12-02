# Developer quick start

Use a branch from current main and synthetic files or test accounts. Component setup and deployment boundaries are in [architecture.md](architecture.md). For a first contribution, the transfer engine needs Go alone and can be tested without Telegram credentials or a GB network account.

```sh
git clone https://github.com/umar-vai/G-B-Community.git
cd G-B-Community/p2pd
go version                     # match go.mod
go test ./...
go vet ./...
go build -o p2pd ./cmd/p2pd
./p2pd serve
```

In a second terminal run `./p2pd status` and `./p2pd send <path-to-a-test-file>`. To test across devices, start the daemon on a second PC on the same trusted LAN and pass the invite to `p2pd get`. Use a separate state directory for each daemon. The [engine README](../p2pd/README.md) documents the local API, flags and Windows test kit. The API binds to loopback and uses a per-process key. Keep keys and invite links out of public logs.

For the desktop build, initialize the root Git submodules, follow [the Windows workflow](../.github/workflows/desktop.yml) for matching MSVC, ATL, SDK and Qt dependencies, and use a test API identity and isolated profile. The transfer-engine workflow runs independently of desktop compilation and requires no release credentials.
