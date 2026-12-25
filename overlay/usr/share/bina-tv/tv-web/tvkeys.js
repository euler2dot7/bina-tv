// Use ordinary web pages with a TV remote: arrows move a highlight, OK clicks, Back goes back.
(() => {
  const PICK = 'a[href],button,input:not([type=hidden]),select,textarea,summary,[role=button],[role=link],[role=tab],[role=menuitem],[tabindex]:not([tabindex="-1"])';
  let cur = null;
  const all = (root = document, out = []) => {  // includes web components
    out.push(...root.querySelectorAll(PICK));
    for (const e of root.querySelectorAll('*')) if (e.shadowRoot) all(e.shadowRoot, out);
    return out;
  };
  const box = e => e.getBoundingClientRect();
  const usable = e => {
    const r = box(e);
    if (r.width < 8 || r.height < 8 || r.right <= 0 || r.left >= innerWidth || r.bottom < -innerHeight || r.top > 2 * innerHeight || e.disabled) return false;
    if (!e.checkVisibility({ opacityProperty: true, visibilityProperty: true })) return false;
    if (r.top < 0 || r.bottom > innerHeight) return true;  // off screen, so nothing can be said about what covers it
    const x = Math.min(Math.max(r.left + r.width / 2, 1), innerWidth - 2), hit = e.getRootNode().elementFromPoint?.(x, r.top + r.height / 2);
    return !hit || e.contains(hit) || hit.contains(e);
  };
  const ring = document.createElement('div');
  ring.style.cssText = 'position:fixed;z-index:2147483647;pointer-events:none;border:5px solid #fff;outline:3px solid #2f6bff;border-radius:10px;box-shadow:0 0 28px #2f6bff;display:none;box-sizing:border-box';
  const place = () => {
    if (!cur?.isConnected || player()) { ring.style.display = 'none'; return; }
    const r = box(cur); Object.assign(ring.style, { display: 'block', left: r.left - 8 + 'px', top: r.top - 8 + 'px', width: r.width + 16 + 'px', height: r.height + 16 + 'px' });
    if (!ring.isConnected) document.documentElement.append(ring);
  };
  const go = e => { cur = e; e.focus({ preventScroll: true }); e.scrollIntoView({ block: 'center', inline: 'nearest' }); place(); setTimeout(place, 350); };
  const move = (dx, dy) => {
    const list = all().filter(e => e !== cur && usable(e));
    if (!cur?.isConnected || !usable(cur)) {  // start with the first thing in the main part of the page
      const f = list.filter(e => box(e).top >= 100 && box(e).bottom <= innerHeight)[0] || list[0]; if (f) go(f); return;
    }
    const a = box(cur), ax = a.left + a.width / 2, ay = a.top + a.height / 2; let best = null, score = Infinity;
    for (const e of list) {
      if (cur.contains(e) || e.contains(cur)) continue;
      const b = box(e), bx = b.left + b.width / 2, by = b.top + b.height / 2;
      const ahead = dx ? (bx - ax) * dx : (by - ay) * dy; if (ahead < 6) continue;
      const gap = Math.max(0, dx > 0 ? b.left - a.right : dx < 0 ? a.left - b.right : dy > 0 ? b.top - a.bottom : a.top - b.bottom);
      const side = dx ? Math.max(0, Math.max(a.top, b.top) - Math.min(a.bottom, b.bottom)) : Math.max(0, Math.max(a.left, b.left) - Math.min(a.right, b.right));
      const s = gap + side * 4 + (dx ? Math.abs(by - ay) : Math.abs(bx - ax)) * .2; if (s < score) { score = s; best = e; }
    }
    if (best) go(best); else if (dy) { scrollBy({ top: dy * innerHeight * .6 }); setTimeout(place, 50); }
  };
  const player = () => [...document.querySelectorAll('video')].find(v => { const r = box(v); return r.width > innerWidth * .8 && r.height > innerHeight * .7 && v.readyState > 0 && v.checkVisibility(); });
  addEventListener('keydown', e => {
    if (e.ctrlKey || e.altKey || e.metaKey) return;
    const v = player(), t = e.target, typing = t.matches?.('input:not([type=button]):not([type=submit]):not([type=checkbox]):not([type=radio]),textarea,[contenteditable]');
    const stop = () => { e.preventDefault(); e.stopImmediatePropagation(); };
    if (e.key === 'Escape') { stop(); if (typing) t.blur(); else if (history.length > 1) history.back(); return; }
    if (v) {
      if (e.key === 'Enter' || e.key === ' ' || e.key === 'MediaPlayPause') { stop(); v.paused ? v.play() : v.pause(); }
      else if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') { stop(); v.currentTime += e.key === 'ArrowLeft' ? -10 : 10; }
      return;
    }
    const d = { ArrowUp: [0, -1], ArrowDown: [0, 1], ArrowLeft: [-1, 0], ArrowRight: [1, 0] }[e.key];
    if (d && !(typing && d[0])) { stop(); move(...d); }
    else if (e.key === 'Enter' && cur?.isConnected && !typing) { stop(); cur.click(); setTimeout(place, 300); }
  }, true);
  for (const ev of ['playing', 'loadeddata', 'resize']) addEventListener(ev, () => setTimeout(place, 100), true);
  addEventListener('scroll', place, { capture: true, passive: true });
})();
