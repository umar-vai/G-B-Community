// Static pages come from dist/ (see assemble.mjs); only the version number needs code.
export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.pathname === '/download/version.json') {
      try {
        const res = await env.API.fetch('https://gb-api/v1/app/latest?channel=beta');
        if (!res.ok) throw new Error(String(res.status));
        const { payload } = await res.json();
        const bytes = Uint8Array.from(atob(payload), (c) => c.charCodeAt(0));
        const { version_string, published_at } = JSON.parse(new TextDecoder().decode(bytes));
        return Response.json({ version_string, published_at }, {
          headers: { 'cache-control': 'public, max-age=300' },
        });
      } catch {
        return Response.json({ error: 'unavailable' }, { status: 503 });
      }
    }
    return env.ASSETS.fetch(request);
  },
};
