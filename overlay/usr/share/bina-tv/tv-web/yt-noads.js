// YouTube describes its ads in the same data as the video. Remove them before the player reads it.
(() => {
  const AD_KEYS = ['adPlacements', 'adSlots', 'playerAds', 'adBreakHeartbeatParams'];
  const AD_ITEMS = ['adSlotRenderer', 'tvMastheadRenderer', 'promotedVideoRenderer', 'promotedSparklesWebRenderer'];
  const isAd = x => x && typeof x === 'object' && (AD_ITEMS.some(k => k in x)
    || (x.richItemRenderer && isAd(x.richItemRenderer.content)));
  const stripPlayer = o => {
    for (const p of [o, o.playerResponse, ...(Array.isArray(o) ? o.map(x => x && x.playerResponse) : [])])
      if (p && typeof p === 'object') for (const k of AD_KEYS) if (k in p) { delete p[k]; window.binaAdsRemoved = (window.binaAdsRemoved || 0) + 1; }
  };
  const stripFeed = o => {
    if (Array.isArray(o)) for (let i = o.length - 1; i >= 0; i--) isAd(o[i]) ? o.splice(i, 1) : stripFeed(o[i]);
    else if (o && typeof o === 'object') for (const k in o) stripFeed(o[k]);
  };
  const clean = (o, deep) => { try { if (o && typeof o === 'object') { stripPlayer(o); if (deep) stripFeed(o); } } catch {} return o; };

  const parse = JSON.parse;
  JSON.parse = function (text, reviver) {
    const o = parse.call(this, text, reviver);
    return clean(o, typeof text === 'string' && AD_ITEMS.some(k => text.includes(k)));
  };
  const json = Response.prototype.json;
  Response.prototype.json = async function () { return clean(await json.call(this), true); };
  for (const name of ['ytInitialPlayerResponse', 'ytInitialData']) {
    let v; Object.defineProperty(window, name, { configurable: true, get: () => v, set: x => { v = clean(x, true); } });
  }
})();
