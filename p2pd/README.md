# p2pd — GB-এর P2P ট্রান্সফার ইঞ্জিন

২ GB-এর বড় ফাইল টেলিগ্রামের বদলে সরাসরি দুই ইউজারের মধ্যে পাঠায়। সাইজ লিমিট নেই, প্রতিটা চাঙ্ক SHA-256 দিয়ে যাচাই হয়, আর অ্যাপ ক্র্যাশ, রিবুট বা নেট কাটার পরেও যেখানে থেমেছিল সেখান থেকে resume করে।

## দুই পথ (v0.2 থেকে একসাথে চলে, Blip-এর মতো)

| পথ | কখন | কীভাবে | স্পিড |
|---|---|---|---|
| **LAN** (`lan`) | দুই PC একই Wi-Fi/LAN-এ | সবসময় চালু TLS listener, port `38492`। প্রেরকের সার্টিফিকেটের SHA-256 invite-এ থাকে, প্রাপক শুধু সেই সার্টিফিকেট মানে (pinning), তাই এনক্রিপ্টেড আর অন্য কেউ সেজে আসতে পারে না। | LAN/ডিস্কের সর্বোচ্চ (কয়েকশো MB/s) |
| **Internet** (`internet`) | ভিন্ন নেটওয়ার্ক | `tsnet` (Tailscale-এর লাইব্রেরি) + আমাদের Headscale (এখন টেস্টে Tailscale-এর সার্ভার)। NAT hole-punch, না পারলে DERP relay। userspace: সিস্টেম VPN বা অ্যাডমিন লাগে না। | প্রেরকের upload স্পিড |

প্রাপক প্রতিবার শুরু বা retry-র সময় আগে invite-এর সব LAN ঠিকানা একসাথে চেষ্টা করে (২.৫ সেকেন্ড), যেটা আগে সঠিক সার্টিফিকেট নিয়ে উত্তর দেয় সেটা নেয়; না পেলে internet পথে যায়। কোন পথে যাচ্ছে তা `route` হিসেবে দেখায়।

Internet পথ ব্যাকগ্রাউন্ডে যুক্ত হয়: `serve` শুরুতেই LAN দিয়ে কাজ শুরু করে, আর লগইন লিংক `GET /api/status`-এর `network.login_url`-এ দেখায় (অ্যাপ সেটা "Sign in" বোতাম হিসেবে দেখায়)। Tailnet-এর UDP port এখন নির্দিষ্ট (`-udp-port`, ডিফল্ট 41642), যাতে firewall rule দেওয়া যায়।

## ব্যবহার

```powershell
# দুই পাশেই
p2pd serve                                   # শুধু LAN (একই Wi-Fi)
p2pd serve -control-url https://ctl.example -authkey KEY   # LAN + internet (আমাদের Headscale)
p2pd serve -tailscale -hostname NAME          # LAN + internet, টেস্ট: Tailscale-এর সার্ভার, লগইন লিংক প্রিন্ট করে

# প্রেরক
p2pd send "D:\Movies\movie-50GB.mkv"         # একটা gb://transfer/... লিংক প্রিন্ট করে

# প্রাপক
p2pd get gb://transfer/eyJ2Ijoy...           # প্রোগ্রেস, স্পিড, ETA, পথ (lan/internet) দেখায়
p2pd ls | pause ID | resume ID | rm ID

# internet পথ যাচাই (v0.3)
p2pd status                                  # শেষে summary: peer DIRECT/RELAY/IDLE, NAT, endpoint
p2pd ping gb-pc2                             # disco ping, DIRECT পেলেই থামে
p2pd serve -v ...                            # magicsock/disco-র বিস্তারিত লগ

# Windows Firewall (TCP 38492 + UDP 41642, সব network type, এই exe-র জন্য)
p2pd firewall check | add | remove           # add নিজেই admin (UAC) চায়
```

GB ডেস্কটপ ক্লায়েন্টে এই লিংকটাই টেলিগ্রাম মেসেজের ভেতর দিয়ে যাবে, আর ক্লায়েন্ট সেটাকে ট্রান্সফার কার্ড হিসেবে দেখাবে।

## প্রোটোকল

* **Invite v2** = `gb://transfer/` + base64url(JSON `{v: 2, a: internet host:port (খালি হতে পারে), l: [LAN host:port...], f: LAN সার্টিফিকেটের SHA-256, i: offer id, t: 192-bit token, n: name, s: size}`)। v1 invite (শুধু `a`) এখনো পড়া যায়।
* প্রাপক **pull** করে (প্রাপক জানে তার কাছে কোন চাঙ্ক আছে, তাই resume সহজ):
  * `GET /v1/t/{id}/manifest` → `{size, chunk_size, chunks, mod_time}`
  * `GET /v1/t/{id}/chunk/{n}` → raw bytes, HTTP trailer-এ `X-Chunk-Sha256`
  * হেডার `Authorization: Bearer <token>`। ভুল token আর অজানা id দুটোতেই একই 404 ফেরত আসে।
* ডিফল্ট চাঙ্ক 16 MiB, প্রতি ডাউনলোডে ৮টা প্যারালাল স্ট্রিম।
* যাচাই হওয়া চাঙ্কের bitmap `downloads.json`-এ রাখা হয়: প্রতি ৫ সেকেন্ডে, আগে ডেটা fsync তারপর bitmap। ফাইল `name.gbpart` হিসেবে আসে আর শেষে rename হয়।
* অফারের পর প্রেরকের ফাইল বদলে গেলে (size/mtime) প্রেরক 409 দেয়, ফলে দুই ভার্সনের ডেটা কখনো মিশে যায় না।
* পিয়ার অফলাইন থাকলে স্টেট `waiting` হয় এবং ৩০ সেকেন্ড পর পর আবার চেষ্টা করে।

## লোকাল API (GB ক্লায়েন্টের জন্য)

শুধু `127.0.0.1`। প্রতিটা রিকোয়েস্টে `X-GB-Key` হেডার লাগে। key আর ঠিকানা থাকে `%LocalAppData%\GB\p2pd\api.json`-এ, প্রতিবার চালু হলে নতুন key তৈরি হয়। ব্রাউজারের পেজ এই API কল করতে পারে না (custom header থাকায় CORS preflight লাগে, আর আমরা সেটার উত্তর দিই না), আর Host-চেক DNS-rebinding আটকায়।

```
GET    /api/status             POST /api/ping {"peer": "name or IP"}
GET    /api/offers                 POST /api/offers {"path": "..."}       DELETE /api/offers/{id}
GET    /api/downloads              POST /api/downloads {"invite": "...", "dir": "..."}
GET    /api/downloads/{id}         POST /api/downloads/{id}/pause | /resume
DELETE /api/downloads/{id}?delete_file=1
```

## বিল্ড ও টেস্ট

```powershell
go test ./p2p/
go build -trimpath -ldflags "-s -w" -o bin/p2pd.exe ./cmd/p2pd
```

২০২৬-১১-২৬ তারিখে এই PC-তে যাচাই করা হয়েছে (Direct মোড, loopback): 5 GiB ফাইল প্রায় 450 MB/s-এ গেছে এবং SHA-256 হুবহু মিলেছে। ৪৯%-এ প্রাপককে `taskkill /F` দিয়ে মেরে আবার চালু করলে নিজে থেকেই resume হয়েছে, প্রেরক শুধু বাকি 3.0 GiB পাঠিয়েছে, আর ফাইল হুবহু মিলেছে।

**Tailnet মোড যাচাই (২০২৬-১১-২৭):** `-tailscale` ফ্ল্যাগ দিয়ে Tailscale-এর নিজের কন্ট্রোল সার্ভার আর ইউজারের ব্যক্তিগত অ্যাকাউন্টে, একই PC-তে দুইটা নোড চালিয়ে পরীক্ষা করা হয়েছে। নোডগুলো লগইন লিংক প্রিন্ট করে, ব্রাউজারে অনুমোদন দিতে হয়, কোনো কী লাগে না।
* 3 GiB ফাইল WireGuard টানেল দিয়ে **direct path**-এ গেছে (relay না) এবং SHA-256 হুবহু মিলেছে। প্রায় 2.6 MB/s এসেছে, তবে তখন টেলিগ্রামের কম্পাইলে CPU 100% ব্যস্ত ছিল, তাই এটা আসল স্পিড না।
* শিক্ষা: দুই নোড আলাদা অ্যাকাউন্টে অনুমোদিত হলে তারা আলাদা tailnet-এ থাকে এবং একে অপরকে দেখে না। এই অবস্থায় tsnet চুপচাপ OS-এর নেটওয়ার্কে ফিরে যায় আর সংযোগ ঝুলে থাকে। এখন `DialContext` আগে পিয়ার লিস্ট দেখে, অজানা পিয়ার হলে সাথে সাথে স্পষ্ট error দেয়। আর `p2pd status` / `GET /api/status` এখন tailnet-এর নাম ও দেখা যায় এমন পিয়ার দেখায় (online, direct endpoint, DERP region)।

**এখনো যাচাই হয়নি:** নিজস্ব Headscale সার্ভারের সাথে (ধাপ ২), আর দুইটা আলাদা PC বা নেটওয়ার্কের মধ্যে আসল স্পিড।
