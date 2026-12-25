// RaiPlay on a TV: refuse the tracking consent, and start live channels at once in Rai's own full-window player.
(() => {
  const live = /^\/dirette\/[\w-]+/.test(location.pathname);
  let consent = false, started = false, tries = 0;
  const timer = setInterval(() => {
    if (!consent) {
      const b = [...document.querySelectorAll('button, a')].find(e => /^\s*continua senza accettare\s*$/i.test(e.textContent));
      if (b) { consent = true; b.click(); return; }
    }
    if (live && !started) {
      const p = document.querySelector('a[data-play-button][data-video-json^="/dirette/"]');
      if (p && customElements.get('rai-player') && tries > 3) { started = true; p.click(); }
    }
    if (++tries > 120 || (consent && started)) clearInterval(timer);
  }, 500);
})();
