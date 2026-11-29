// Runs with the bundled Deno and a temporary Chromium profile.
const [browser, profile, pageUrl, proxy] = Deno.args;
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const isWeb = (url) => /^https?:\/\//i.test(url);
const child = new Deno.Command(browser, {
  args: [
    "--headless=new",
    "--no-first-run",
    "--no-default-browser-check",
    "--disable-background-networking",
    "--disable-extensions",
    "--mute-audio",
    "--autoplay-policy=no-user-gesture-required",
    "--remote-debugging-address=127.0.0.1",
    "--remote-debugging-port=0",
    "--user-data-dir=" + profile,
    proxy ? "--proxy-server=" + proxy : "--no-proxy-server",
    "about:blank",
  ],
  stdin: "null",
  stdout: "null",
  stderr: "null",
}).spawn();

let socket;
try {
  const deadline = Date.now() + 5000;
  let tabs = [];
  while (Date.now() < deadline && !tabs.length) {
    try {
      const port = (await Deno.readTextFile(profile + "/DevToolsActivePort")).split("\n")[0].trim();
      if (/^\d{1,5}$/.test(port)) {
        const response = await fetch("http://127.0.0.1:" + port + "/json/list", {
          signal: AbortSignal.timeout(750),
        });
        tabs = await response.json();
      }
    } catch {
      // Chromium writes the port file after the debugger starts.
    }
    if (!tabs.length) await delay(100);
  }
  const endpoint = tabs.find((tab) => tab.type === "page")?.webSocketDebuggerUrl;
  if (!endpoint || !/^ws:\/\/127\.0\.0\.1:\d+\/devtools\/page\//.test(endpoint)) {
    throw new Error("Chromium's local debugger did not start");
  }
  socket = new WebSocket(endpoint);
  await new Promise((resolve, reject) => {
    socket.addEventListener("open", resolve, { once: true });
    socket.addEventListener("error", reject, { once: true });
  });
  let id = 0;
  const pending = new Map();
  function send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const requestId = ++id;
      const timer = setTimeout(() => {
        pending.delete(requestId);
        reject(new Error(method + " timed out"));
      }, 2500);
      pending.set(requestId, (answer) => {
        clearTimeout(timer);
        if (answer.error) reject(new Error(method + " failed"));
        else resolve(answer.result ?? {});
      });
      socket.send(JSON.stringify({ id: requestId, method, params }));
    });
  }
  const headers = new Map();
  const streams = new Map();
  socket.addEventListener("message", ({ data }) => {
    const message = JSON.parse(data);
    if (message.id) {
      pending.get(message.id)?.(message);
      pending.delete(message.id);
      return;
    }
    if (message.method === "Network.requestWillBeSent" && headers.size < 1500) {
      headers.set(message.params.requestId, message.params.request.headers);
      return;
    }
    if (message.method !== "Network.responseReceived" || streams.size >= 16) return;
    const { response, requestId } = message.params;
    const { url, mimeType, status } = response;
    if (!isWeb(url) || status < 200 || status >= 300 || streams.has(url)) return;
    const path = new URL(url).pathname.toLowerCase();
    const mime = mimeType.toLowerCase();
    const kind = /mpegurl/.test(mime) || path.endsWith(".m3u8") ? "hls"
      : /dash\+xml/.test(mime) || path.endsWith(".mpd") ? "dash"
      : /^(video|audio)\//.test(mime) && !/\.(ts|m4s|cmfv|cmfa|aac)$/.test(path) ? "file" : "";
    if (!kind) return;
    const requestHeaders = headers.get(requestId) ?? {};
    const details = Object.fromEntries(Object.entries(requestHeaders).filter(
      ([name]) => /^(user-agent|origin|referer)$/i.test(name),
    ));
    streams.set(url, { url, kind, headers: details, master: false });
  });

  await send("Network.enable");
  // navigation completion varies by player. The network observation has its own deadline.
  send("Page.navigate", { url: pageUrl }).catch(() => {});
  const observedUntil = Date.now() + 8500;
  let first = 0;
  while (Date.now() < observedUntil) {
    if (streams.size && !first) first = Date.now();
    if (first && Date.now() - first >= 2300) break;
    await delay(150);
  }
  const title = await send("Runtime.evaluate", { expression: "document.title", returnByValue: true })
    .then((result) => String(result.result?.value ?? ""))
    .catch(() => "");
  const result = await Promise.all([...streams.values()].map(async (stream) => {
    const { cookies = [] } = await send("Network.getCookies", { urls: [stream.url] }).catch(() => ({}));
    const referer = Object.entries(stream.headers).find(([key]) => key.toLowerCase() === "referer")?.[1];
    return {
      ...stream,
      referer: typeof referer === "string" ? referer : "",
      cookies: cookies.slice(0, 100).map((cookie) => ({
        ...cookie,
        hostOnly: !cookie.domain.startsWith("."),
        expirationDate: cookie.expires,
      })),
    };
  }));
  console.log(JSON.stringify({ title, pageUrl, streams: result }));
} finally {
  socket?.close();
  try {
    child.kill("SIGKILL");
  } catch {
    // It had already exited.
  }
  await child.status.catch(() => {});
}
