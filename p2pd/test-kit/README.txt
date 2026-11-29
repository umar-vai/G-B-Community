GB P2P speed test - second PC kit (command line, without the GB app)
====================================================================

Prefer testing with the GB app itself (docs/LAN-TEST.md and
docs/INTERNET-TEST.md). This kit is the fallback when only p2pd.exe is wanted.

Nothing needs to be installed (no Tailscale app, no Go). Copy this whole folder
to the second PC, then:

  0. Double-click 0-allow-firewall.bat once and click "Yes" in the admin
     prompt. It adds Windows Firewall rules for this p2pd.exe (TCP 38492 for
     same Wi-Fi, UDP 41642 for direct internet paths). If you move the
     folder, run it again (the rules are tied to the exe's path).
       - "Windows protected your PC" (not signed yet): "More info" -> "Run anyway".

  1. Double-click 1-start-receiver.bat
       - It starts the engine minimized and shows a https://login.tailscale.com/...
         link. Approve it with the SAME Tailscale account as the first PC.
         On a friend's PC: send that link on Telegram to the account owner, who
         opens it in their own browser and clicks Connect. The friend never
         needs the owner's password.
       - When it says "Ready", go on.

  2. On the first PC you get a link that starts with  gb://transfer/
     Copy it to this PC (Telegram "Saved Messages" works well).

  3. Double-click 2-receive-file.bat. It first pings gb-pc1 and prints
     DIRECT or RELAY, then asks for the link and a folder, then shows
     progress, speed and ETA, the path used, and the SHA-256.

  3-check-path.bat shows the path again at any time.

Logs: p2pd.log in this folder (detailed network log, -v). Send it to the
developer if the path stays RELAY.

If C: is full: copy this whole folder to another drive and run it from there.
Afterwards: close the minimized "GB p2pd" window, delete this folder, remove the
"gb-pc2" device from https://login.tailscale.com/admin/machines and run
  p2pd.exe firewall remove
before deleting, to drop the firewall rules.
