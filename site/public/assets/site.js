// Dotted globe with a marker on Bangladesh. Decorative: it shows no live data.
(() => {
  const canvas = document.getElementById('globe');
  if (canvas) {
    const g = canvas.getContext('2d');
    const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
    const points = [];
    for (let i = 0; i < 1100; i++) {
      const y = 1 - (i / 1099) * 2;
      points.push([Math.asin(y), (i * 2.39996323) % (Math.PI * 2)]);
    }
    const home = [23.8 * Math.PI / 180, 90.4 * Math.PI / 180];
    const peers = [[51.5, -0.1], [1.35, 103.8], [25.2, 55.3], [35.7, 139.7], [40.7, -74]]
      .map((p) => p.map((v) => v * Math.PI / 180));
    let size = 0;
    let visible = true;
    const vector = (lat, lon, spin) => [
      Math.cos(lat) * Math.sin(lon + spin), Math.sin(lat), Math.cos(lat) * Math.cos(lon + spin),
    ];
    const resize = () => {
      size = canvas.clientWidth;
      canvas.width = canvas.height = Math.round(size * Math.min(devicePixelRatio || 1, 2));
      g.setTransform(canvas.width / size, 0, 0, canvas.width / size, 0, 0);
    };
    const draw = (time) => {
      const r = size * 0.42;
      const c = size / 2;
      // Keeps Bangladesh in view while the globe drifts.
      const spin = -home[1] + (still ? 0 : Math.sin(time / 9000) * 0.8);
      const at = (v, lift = 1) => [c + v[0] * r * lift, c - v[1] * r * lift];
      g.clearRect(0, 0, size, size);
      g.strokeStyle = 'rgba(214,228,236,.26)';
      g.beginPath(); g.arc(c, c, r, 0, Math.PI * 2); g.stroke();
      for (const [lat, lon] of points) {
        const v = vector(lat, lon, spin);
        if (v[2] < 0) continue;
        g.fillStyle = `rgba(228,236,241,${0.12 + v[2] * 0.5})`;
        const [x, y] = at(v);
        g.fillRect(x, y, 1.6, 1.6);
      }
      const from = vector(home[0], home[1], spin);
      peers.forEach(([lat, lon], n) => {
        const to = vector(lat, lon, spin);
        g.strokeStyle = 'rgba(255,51,68,.55)';
        g.beginPath();
        let pen = false;
        let dot = null;
        const phase = still ? 0.5 : ((time / 3200) + n / peers.length) % 1;
        for (let i = 0; i <= 48; i++) {
          const t = i / 48;
          const m = from.map((f, k) => f * (1 - t) + to[k] * t);
          const len = Math.hypot(...m) || 1;
          const u = m.map((k) => k / len);
          if (u[2] < 0) { pen = false; continue; }
          const [x, y] = at(u, 1 + Math.sin(Math.PI * t) * 0.14);
          pen ? g.lineTo(x, y) : g.moveTo(x, y);
          pen = true;
          if (Math.abs(t - phase) < 1 / 96) dot = [x, y];
        }
        g.stroke();
        if (dot) { g.fillStyle = '#fff'; g.fillRect(dot[0] - 1.5, dot[1] - 1.5, 3, 3); }
      });
      if (from[2] > 0) {
        const [x, y] = at(from);
        const pulse = still ? 0.4 : (time / 1600) % 1;
        g.fillStyle = '#ff3344'; g.fillRect(x - 3, y - 3, 6, 6);
        g.strokeStyle = `rgba(255,51,68,${1 - pulse})`;
        g.beginPath(); g.arc(x, y, 5 + pulse * 18, 0, Math.PI * 2); g.stroke();
      }
    };
    const loop = (time) => {
      if (visible) draw(time);
      requestAnimationFrame(loop);
    };
    new ResizeObserver(() => { resize(); draw(0); }).observe(canvas);
    new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; }).observe(canvas);
    if (!still) requestAnimationFrame(loop);
  }

  const version = document.querySelectorAll('[data-version]');
  if (version.length) {
    fetch('/download/version.json')
      .then((res) => (res.ok ? res.json() : null))
      .then((v) => {
        if (!v || !v.version_string) return;
        version.forEach((el) => { el.textContent = 'v' + v.version_string; });
      })
      .catch(() => {});
  }
})();
