# LAN transfer and desktop navigation validation

## Windows acceptance test

Use two Windows PCs and two test accounts on the same trusted Wi-Fi or Ethernet network. Start with v0.4.0 on both test profiles, then upgrade both to the candidate build. Keep GB running on the sending PC. Leave the GB network off to prove the LAN path independently.

| Test | Expected result |
|---|---|
| Send a small image to the other account | The receiver sees a file offer card with name, size and Accept. The file stays untouched before Accept. |
| Accept a large synthetic file | The card shows progress and XFER reports Same Wi-Fi. Pause and resume from XFER. Wait for completion, reopen the chat and open the file from the finished card. Compare SHA-256 with the source. |
| Return to a v0.4.0 offer and open an offer from the upgraded app on v0.4.0 | The new desktop renders the original offer as a card. The old desktop can still use the legacy invite payload. |
| Cancel firewall authorization or test a managed explicit Block | The sender gets a visible repair or administrator message. The receiver sees a waiting state. |
| Repeat on a clean install, after an upgrade, and with TCP 38492 occupied | The listener port in status matches the offer and the program-specific LAN rule. Repair must work while the actual listener is active. |
| Open emoji, stickers or GIFs as a popup and as a pinned third column | Switch Chats → Feed → Chats without clicking a conversation. The Feed has no chat picker. Chats has no Feed content, map, friend requests or mini-chat shortcuts. |
| Repeat on narrow and wide windows and open a chat via a Feed shortcut | The conversation opens directly. Optional chat info is available through the existing chat controls. |
| Open Xload | The rail and downloader header say Xload. Download actions and existing files are still available. |

Use a fresh offer after the sender changes IP or listener port. In Windows Defender Firewall, permit the sender's installed `p2pd.exe` on the active TCP port for the local subnet. The built-in button asks for administrator permission and manages GB's own rules. If an explicit block remains, have the machine administrator review it. Test on a network without guest/client isolation. For an offer labeled LAN-only, an internet connection or a receiver-side bridge login cannot make the sender reachable.

## Maintainer handoff

Use a draft PR for code review and attach the p2pd CI link, native Windows desktop build, and two-PC evidence. Keep the build number at 4 until the acceptance test passes. Proceed through [release safety](release-safety.md) before preparing the signed update. Browser and native tests use synthetic data. Do not attach real chats, transfer invites, IP addresses or API keys to a public report.

The next engine project is to document and stabilize the existing Go API and extract a supported CLI/SDK after the LAN update is verified. Audit the exported surface, module path, error model and compatibility before promising API stability. Treat the bridge as a separate end-to-end validation effort.

## Candidate evidence

The Go package tests, go vet and five consecutive race-detector runs passed on Linux with Go 1.27.4. The race detector initially found a shared test delay changed while the chunk handler was reading it; the fixture now uses atomic access. The Windows amd64 engine and its tests cross-compiled; no Windows test binary was executed in that check. The new fallback-port regression uses a real TCP listener, verifies the advertised port in status and invite, and compares the received file to the source hash. Native desktop compilation and two-PC Windows acceptance are still required.

GitHub Actions also passed the engine tests and Go vet on [native Windows and Linux](https://github.com/umar-vai/G-B-Community/actions/runs/46703607822), with the race detector on Linux. The [Windows desktop validation](https://github.com/umar-vai/G-B-Community/actions/runs/46703970260) was dispatched for the same code commit (53acff8). Check that run and attach the two-PC acceptance results before releasing.


## Direct Internet and Feed checks for v0.5.0

- On two distinct internet connections, test a directly reachable public IPv6 or IPv4 sender and allow the transfer TCP port in its firewall. Confirm the route is Internet, then compare file hashes. The sender advertises its own public interface addresses. The desktop no longer starts Tailscale, and file data stays on the pinned peer TLS connection. Public-endpoint reachability depends on the sender’s router and firewall. This release candidate has no NAT traversal server or relay.
- Test a pair with no reachable public endpoint. The application must report a direct connection failure, never send file data through the cloud, and leave LAN transfer available.
- Scroll with the pointer beside the cards and over the timeline; the scrollbar is hidden and the posts stay centered. In the inline comment preview and the comments box, verify profile photos and navigation to the author.
- In mini chat, check the author’s avatar and message alignment on the right for outgoing and the left for incoming messages.
- Verify a typed Jatrabari match within Dhaka, then verify the saved or user-picked pin wins over the viewer-only GeoIP fallback. GeoIP is an approximate city marker. Friend nodes respect each user’s sharing settings. Active file arcs are local to the two participants, depend on visible locations, and disappear when data stops. No raw IP, chat relationship graph or transfer history is displayed by the map.

### v0.5.0 field report, 3 December 2026 (Dhaka)

The chat card arrived and was accepted on two Windows PCs, but both attempts remained at zero bytes. The sender reported no public endpoint and its LAN address was on a different private address range from the receiver. This proves delivery of the offer, while the two PCs' physical network topology and the router or ISP's NAT are unverified. The receiver's public-address indicator cannot make an incoming offer reachable because v0.5.0 only connects from receiver to sender.

Use a fresh, small synthetic offer on one trusted LAN first. If that works, repeat across two independent networks in each direction. Record the route shown on each side and whether a public endpoint was advertised, without recording addresses or tokens. Test a receiver-initiated pull and, if implemented, a sender-initiated connection to a reachable receiver. Any future reverse connection must start after the intended recipient accepts, authenticate both endpoints, preserve file verification and resume, and keep file bytes off relay servers.

### Direct Internet follow-up

Both Windows PCs need the candidate desktop and its bundled transfer engine. Create a fresh offer in a one-to-one chat after upgrading. With the sender on a different network and no public inbound address, use a receiving PC with a reachable public address. Accept from the chat card, approve GB's Private-network firewall rule on the receiving PC when needed, and check that the transfer reports Internet and the output SHA-256 matches. Reverse the roles and repeat with both PCs reachable. Test the case where neither can receive an incoming connection and confirm the app stops waiting for the reverse connection and offers Retry.

The first connection attempt still uses the existing pull route. A fresh, signed reverse request goes only to the sender in the existing chat, after acceptance. The sender can open a direct connection to the receiver, which then pulls the existing authenticated manifest and verified chunks over the same socket. A reverse request expires in 45 seconds. A fresh Retry from the chat creates a new request and can reuse verified chunks. The chat carries connection details only. The file stays between PCs. This route does not traverse all NATs and does not use a relay.

### Both PCs lack a public interface address

For a real Windows test on separate Wi-Fi networks, use a router you administer. On one PC open XFER → … → Open direct route on this router. Confirm the temporary UPnP request and authorize the Windows Private-network rule for the transfer engine when prompted. If the router has public IPv4 and grants the lease, XFER shows a router route. The other PC must still be able to reach it. Create a fresh offer so it includes the mapped port, then Accept from a private chat. Verify the route is Internet and compare file SHA-256. Repeat with the router route on the receiver to exercise the reverse connection.

The router request forwards one TCP port to the existing authenticated transfer listener for two hours. It contacts the default local gateway only and is never automatic. UPnP must support a finite lease. No public endpoint is advertised for a private or shared ISP address. Router-disabled UPnP, upstream NAT and blocked inbound traffic remain possible, and the app uses no relay. The displayed router route is not a remote reachability test.
