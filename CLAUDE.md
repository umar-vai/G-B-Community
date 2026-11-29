# G&B Community: notes for coding agents

This repository is the master copy of the product (see README.md for the layout
and the release flow). It is **public**: never commit keys, tokens, personal
details, screenshots of real chats, or internal planning notes.

- The user writes in Bengali; reply in Bengali. Code and commands stay English.
- Commit and push only when the user asks. A push to `main` deploys the
  backend and the website, and publishes an app update when `kVersion` rose.
- `desktop/` is a Telegram Desktop fork: follow `desktop/AGENTS.md`. All our
  code is in `desktop/Telegram/SourceFiles/gb/`; upstream files only get small
  `// GB:` hooks. Submodules are declared in the root `.gitmodules`.
- `web/` is a Telegram Web A fork: follow `web/AGENTS.md`. Its build puts the
  API id and hash into public JavaScript, so ask the user before publishing it.
- The Windows executable keeps the name `Telegram.exe`: installed updaters
  replace that file name. The product name shown to people is G&B Community.
- Cloudflare account `1fdb3252722874771d6dc733d7cd6cb4` only. Do not touch
  other Workers in that account.
- The website must only claim features that exist; mark plans as plans.
