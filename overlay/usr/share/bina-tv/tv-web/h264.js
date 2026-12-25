(() => {
  const blocked = t => /vp0?[89]|av01/i.test(t) || +(/framerate=(\d+)/.exec(t) || [])[1] > 30
    || +(/height=(\d+)/.exec(t) || [])[1] > 720;
  const supported = MediaSource.isTypeSupported.bind(MediaSource);
  MediaSource.isTypeSupported = t => !blocked(t) && supported(t);
  const can = HTMLMediaElement.prototype.canPlayType;
  HTMLMediaElement.prototype.canPlayType = function (t) { return blocked(t) ? '' : can.call(this, t); };
})();
