// Veyra Shields redirect resources (`$redirect=<name>`): small stand-ins served instead of a
// blocked ad or analytics script, so pages that expect the script keep working. Veyra's own
// minimal implementations of the public APIs those scripts expose (no code from uBlock Origin).
// Licence: the Veyra project's own.
//
// Format, read by app/services/shields/rust/src/scriptlets.rs: every resource starts with
//   // @redirect <name> [aliases=a,b] [mime=<type>]
// and runs to the next marker. mime defaults to application/javascript.

// @redirect google-analytics_analytics.js aliases=google-analytics.com/analytics.js,googletagmanager_gtm.js,googletagmanager.com/gtm.js,google-analytics_ga.js,google-analytics.com/ga.js
(function () {
  'use strict';
  const noop = function () {};
  // analytics.js: ga(); the command queue's hitCallback must still run.
  const ga = function () {
    const a = arguments;
    const last = a.length ? a[a.length - 1] : null;
    if (last && typeof last === 'object' && typeof last.hitCallback === 'function') {
      try { last.hitCallback(); } catch (e) {}
    }
  };
  ga.create = function () { return { get: noop, set: noop, send: noop }; };
  ga.getByName = function () { return null; };
  ga.getAll = function () { return []; };
  ga.remove = noop;
  ga.loaded = true;
  const name = window.GoogleAnalyticsObject || 'ga';
  const queue = window[name] && window[name].q;
  window[name] = ga;
  if (Array.isArray(queue)) for (const args of queue) { try { ga.apply(null, args); } catch (e) {} }
  // ga.js (_gaq) and gtag/gtm dataLayer: eventCallback must still run.
  const gaq = { push: function (c) { if (typeof c === 'function') { try { c(); } catch (e) {} } return 0; } };
  window._gaq = gaq;
  window._gat = { _getTracker: function () { return { _trackPageview: noop, _trackEvent: noop, _setAccount: noop }; }, _getTrackerByName: function () { return {}; } };
  const dl = window.dataLayer;
  if (dl instanceof Object) {
    if (dl.hide instanceof Object && typeof dl.hide.end === 'function') { try { dl.hide.end(); } catch (e) {} }
    const run = function (o) {
      if (o && typeof o.eventCallback === 'function') { setTimeout(o.eventCallback, 1); }
    };
    if (Array.isArray(dl)) { dl.forEach(run); dl.push = function (o) { run(o); return 0; }; }
  }
})();

// @redirect googletagservices_gpt.js aliases=googletagservices.com/gpt.js
(function () {
  'use strict';
  // Google Publisher Tag: a googletag whose slots never get ads.
  const noop = function () {};
  const noopThis = function () { return this; };
  const slot = function (path, id) {
    const s = {
      addService: noopThis, clearCategoryExclusions: noopThis, clearTargeting: noopThis,
      defineSizeMapping: noopThis, get: function () { return null; },
      getAdUnitPath: function () { return path || ''; }, getAttributeKeys: function () { return []; },
      getCategoryExclusions: function () { return []; }, getDomId: function () { return id || ''; },
      getSlotElementId: function () { return id || ''; }, getSlotId: function () { return { getId: function () { return id || ''; } }; },
      getTargeting: function () { return []; }, getTargetingKeys: function () { return []; },
      getResponseInformation: function () { return null; }, set: noopThis, setCategoryExclusion: noopThis,
      setClickUrl: noopThis, setCollapseEmptyDiv: noopThis, setConfig: noopThis, setTargeting: noopThis,
      setForceSafeFrame: noopThis, setSafeFrameConfig: noopThis, updateTargetingFromMap: noopThis,
    };
    return s;
  };
  const pubads = {
    addEventListener: noopThis, removeEventListener: noopThis, clear: noop, clearCategoryExclusions: noopThis,
    clearTagForChildDirectedTreatment: noopThis, clearTargeting: noopThis, collapseEmptyDivs: noop,
    defineOutOfPagePassback: function () { return slot(); }, definePassback: function () { return slot(); },
    disableInitialLoad: noop, display: noop, enableAsyncRendering: noop, enableLazyLoad: noop,
    enableSingleRequest: noop, enableSyncRendering: noop, enableVideoAds: noop, get: function () { return null; },
    getAttributeKeys: function () { return []; }, getTargeting: function () { return []; },
    getTargetingKeys: function () { return []; }, getSlots: function () { return []; }, isInitialLoadDisabled: function () { return true; },
    refresh: noop, set: noopThis, setCategoryExclusion: noopThis, setCentering: noop, setCookieOptions: noopThis,
    setForceSafeFrame: noopThis, setLocation: noopThis, setPrivacySettings: noopThis, setPublisherProvidedId: noopThis,
    setRequestNonPersonalizedAds: noopThis, setSafeFrameConfig: noopThis, setTagForChildDirectedTreatment: noopThis,
    setTargeting: noopThis, setVideoContent: noopThis, updateCorrelator: noop,
  };
  const companion = { addEventListener: noopThis, removeEventListener: noopThis, enableSyncLoading: noop, setRefreshUnfilledSlots: noop };
  const content = { addEventListener: noopThis, removeEventListener: noopThis, setContent: noop };
  const old = window.googletag && window.googletag.cmd;
  const cmd = { push: function (f) { if (typeof f === 'function') { try { f(); } catch (e) {} } return 1; } };
  window.googletag = {
    apiReady: true, pubadsReady: true, cmd: cmd,
    companionAds: function () { return companion; }, content: function () { return content; },
    defineOutOfPageSlot: function (p, id) { return slot(p, id); }, defineSlot: function (p, s, id) { return slot(p, id); },
    destroySlots: noop, disablePublisherConsole: noop, display: noop, enableServices: noop,
    getVersion: function () { return ''; }, pubads: function () { return pubads; }, setAdIframeTitle: noop,
    setConfig: noop, sizeMapping: function () { return { addSize: noopThis, build: function () { return []; } }; },
  };
  if (Array.isArray(old)) for (const f of old) cmd.push(f);
})();

// @redirect googlesyndication_adsbygoogle.js aliases=googlesyndication.com/adsbygoogle.js
(function () {
  'use strict';
  // AdSense: adsbygoogle.push() accepts and ignores; ins elements look "done".
  const old = window.adsbygoogle;
  const done = function () {
    for (const ins of document.querySelectorAll('ins.adsbygoogle')) {
      if (ins.hasAttribute('data-adsbygoogle-status')) continue;
      ins.setAttribute('data-adsbygoogle-status', 'done');
      ins.style.setProperty('display', 'none', 'important');
    }
  };
  window.adsbygoogle = { loaded: true, push: function () { done(); } };
  if (Array.isArray(old)) done();
})();

// @redirect amazon_apstag.js aliases=amazon-adsystem.com/aax2/apstag.js
(function () {
  'use strict';
  // Amazon Publisher Services: fetchBids answers with no bids.
  const noop = function () {};
  const old = window.apstag && window.apstag._Q;
  window.apstag = {
    _Q: [], init: noop, setDisplayBids: noop, targetingKeys: function () { return []; },
    fetchBids: function (cfg, cb) { if (typeof cb === 'function') { setTimeout(function () { cb([]); }, 1); } },
  };
  if (Array.isArray(old)) for (const e of old) { if (e && e[0] === 'f' && e[1]) window.apstag.fetchBids(e[1][0], e[1][1]); }
})();

// @redirect google-ima.js aliases=google-ima3,imasdk.googleapis.com/js/sdkloader/ima3.js
(function () {
  'use strict';
  // The Google IMA SDK (video ads): an ads loader that always reports "no ads", so players skip
  // straight to the content.
  if (window.google && window.google.ima && window.google.ima.VERSION) return;
  const listeners = function () {
    const map = new Map();
    return {
      addEventListener: function (t, f) { if (!map.has(t)) map.set(t, []); map.get(t).push(f); },
      removeEventListener: function (t, f) { const a = map.get(t) || []; const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); },
      fire: function (t, e) { for (const f of (map.get(t) || []).slice()) { try { f(e); } catch (x) {} } },
    };
  };
  const AdError = function (msg, code) { this.message = msg; this.errorCode = code || 1009; };
  AdError.prototype.getErrorCode = function () { return this.errorCode; };
  AdError.prototype.getMessage = function () { return this.message; };
  AdError.prototype.getType = function () { return 'adLoadError'; };
  AdError.prototype.getVastErrorCode = function () { return 303; };
  AdError.prototype.getInnerError = function () { return null; };
  AdError.prototype.toString = function () { return 'AdError ' + this.errorCode + ': ' + this.message; };
  AdError.ErrorCode = { VAST_EMPTY_RESPONSE: 1009, UNKNOWN_ERROR: 900 };
  AdError.Type = { AD_LOAD: 'adLoadError', AD_PLAY: 'adPlayError' };
  const AdErrorEvent = function (err) { this.error = err; this.type = 'adError'; };
  AdErrorEvent.prototype.getError = function () { return this.error; };
  AdErrorEvent.prototype.getUserRequestContext = function () { return {}; };
  AdErrorEvent.Type = { AD_ERROR: 'adError' };
  const AdDisplayContainer = function () {};
  AdDisplayContainer.prototype.initialize = function () {};
  AdDisplayContainer.prototype.destroy = function () {};
  const AdsLoader = function () { this.l = listeners(); };
  AdsLoader.prototype.addEventListener = function (t, f) { this.l.addEventListener(t, f); };
  AdsLoader.prototype.removeEventListener = function (t, f) { this.l.removeEventListener(t, f); };
  AdsLoader.prototype.contentComplete = function () {};
  AdsLoader.prototype.destroy = function () {};
  AdsLoader.prototype.getSettings = function () { return settings; };
  AdsLoader.prototype.requestAds = function () {
    const self = this;
    setTimeout(function () {
      self.l.fire('adError', new AdErrorEvent(new AdError('No ads (blocked by Veyra Shields)', 1009)));
    }, 1);
  };
  const AdsManagerLoadedEvent = function () {};
  AdsManagerLoadedEvent.Type = { ADS_MANAGER_LOADED: 'adsManagerLoaded' };
  const AdEvent = function (t) { this.type = t; };
  AdEvent.Type = {
    ALL_ADS_COMPLETED: 'allAdsCompleted', CONTENT_PAUSE_REQUESTED: 'contentPauseRequested',
    CONTENT_RESUME_REQUESTED: 'contentResumeRequested', LOADED: 'loaded', STARTED: 'start',
    COMPLETE: 'complete', SKIPPED: 'skip', CLICK: 'click', PAUSED: 'pause', RESUMED: 'resume',
    AD_BREAK_READY: 'adBreakReady', AD_METADATA: 'adMetadata', LOG: 'log', IMPRESSION: 'impression',
  };
  const AdsRequest = function () {};
  AdsRequest.prototype.setAdWillAutoPlay = function () {};
  AdsRequest.prototype.setAdWillPlayMuted = function () {};
  AdsRequest.prototype.setContinuousPlayback = function () {};
  const AdsRenderingSettings = function () {};
  const settings = {
    getCompanionBackfill: function () {}, getDisableCustomPlaybackForIOS10Plus: function () { return false; },
    getLocale: function () { return 'en'; }, getNumRedirects: function () { return 0; }, getPlayerType: function () { return ''; },
    getPlayerVersion: function () { return ''; }, getPpid: function () { return ''; }, isCookiesEnabled: function () { return false; },
    setAutoPlayAdBreaks: function () {}, setCompanionBackfill: function () {}, setCookiesEnabled: function () {},
    setDisableCustomPlaybackForIOS10Plus: function () {}, setFeatureFlags: function () {}, setLocale: function () {},
    setNumRedirects: function () {}, setPlayerType: function () {}, setPlayerVersion: function () {}, setPpid: function () {},
    setSessionId: function () {}, setVpaidAllowed: function () {}, setVpaidMode: function () {},
  };
  window.google = window.google || {};
  window.google.ima = {
    AdDisplayContainer, AdError, AdErrorEvent, AdEvent, AdsLoader, AdsManagerLoadedEvent, AdsRenderingSettings,
    AdsRequest, settings, VERSION: '3.517.2',
    ImaSdkSettings: { CompanionBackfillMode: { ALWAYS: 'always', ON_MASTER_AD: 'on_master_ad' }, VpaidMode: { DISABLED: 0, ENABLED: 1, INSECURE: 2 } },
    UiElements: { AD_ATTRIBUTION: 'adAttribution', COUNTDOWN: 'countdown' },
    ViewMode: { NORMAL: 'normal', FULLSCREEN: 'fullscreen' },
    OmidAccessMode: { LIMITED: 'limited', DOMAIN: 'domain', FULL: 'full' },
  };
})();

// @redirect prebid-ads.js
(function () {
  'use strict';
  // Ad-block probes ("prebid-ads.js", "ads.js") that only set a flag.
  window.canRunAds = true;
  window.isAdBlockActive = false;
})();

// @redirect fingerprint2.js
(function () {
  'use strict';
  const hash = '74cc1c5e84d9c64ad1e24bc5cd49e1a1';
  const Fp = function () {};
  Fp.get = function (o, cb) { if (typeof o === 'function') cb = o; setTimeout(function () { cb([]); }, 1); };
  Fp.getPromise = function () { return Promise.resolve([]); };
  Fp.getV18 = function (o, cb) { if (typeof o === 'function') cb = o; setTimeout(function () { cb(hash, []); }, 1); };
  Fp.x64hash128 = function () { return hash; };
  Fp.prototype.get = function (o, cb) { if (typeof o === 'function') cb = o; setTimeout(function () { cb(hash, []); }, 1); };
  window.Fingerprint2 = Fp;
  window.Fingerprint = Fp;
})();

// @redirect fingerprint3.js
(function () {
  'use strict';
  const visitorId = '74cc1c5e84d9c64ad1e24bc5cd49e1a1';
  const agent = { get: function () { return Promise.resolve({ visitorId: visitorId, confidence: { score: 0.5 }, components: {} }); } };
  window.FingerprintJS = { hashComponents: function () { return visitorId; }, load: function () { return Promise.resolve(agent); } };
})();

// @redirect chartbeat.js
(function () {
  'use strict';
  window.pSUPERFLY = { activity: function () {}, virtualPage: function () {} };
})();

// @redirect scorecardresearch_beacon.js aliases=scorecardresearch.com/beacon.js
(function () {
  'use strict';
  window.COMSCORE = { purge: function () { window._comscore = []; }, beacon: function () {} };
})();

// @redirect outbrain-widget.js aliases=widgets.outbrain.com/outbrain.js
(function () {
  'use strict';
  const noop = function () {};
  window.OBR = window.OBR || {};
  window.OBR.extern = { closeCard: noop, getCountOfRecs: noop, getStat: noop, getLastClickedUrl: noop, onOdbReturn: noop, onRecsReceived: noop, refreshSpecificWidget: noop, refreshWidget: noop, reloadWidget: noop, researchWidget: noop, returnedHtmlData: noop, returnedIrdData: noop, returnedJsonData: noop, scrollLoad: noop, showDescription: noop, showRecInIframe: noop, userClick: noop, videoAvailable: noop };
})();

// @redirect optimizely.js
(function () {
  'use strict';
  window.optimizely = { push: function () {}, get: function () { return {}; }, initialized: true };
})();

// @redirect popads.net.js
(function () {
  'use strict';
  try { Object.defineProperties(window, { PopAds: { value: {} }, popns: { value: {} } }); } catch (e) {}
})();

// @redirect nobab2.js aliases=nobab.js
(function () {
  'use strict';
  // BlockAdBlock v2 probes: report "no ad blocker".
  window.blockAdBlock = window.blockAdBlock || { on: function (d, f) { if (!d && typeof f === 'function') f(); return this; }, onDetected: function () { return this; }, onNotDetected: function (f) { if (typeof f === 'function') f(); return this; }, check: function () { return true; }, setOption: function () {} };
})();

// @redirect doubleclick_instream_ad_status.js
window.google_ad_status = 1;

// @redirect nitropay_ads.js
(function () {
  'use strict';
  window.nitroAds = { createAd: function () { return Promise.resolve(); }, addUserToken: function () {}, queue: [], loaded: true };
})();

// @redirect sensors-analytics.js
(function () {
  'use strict';
  const noop = function () {};
  window.sensorsDataAnalytic201505 = { init: noop, track: noop, quick: noop, register: noop, login: noop, logout: noop, setProfile: noop, use: noop };
})();

// @redirect hd-main.js
(function () {
  'use strict';
  window.L = window.L || {};
})();

// @redirect noopvast-2.0 aliases=noop-vast2.xml mime=text/xml
<?xml version="1.0" encoding="UTF-8"?><VAST version="2.0"></VAST>

// @redirect noopvast-3.0 aliases=noop-vast3.xml mime=text/xml
<?xml version="1.0" encoding="UTF-8"?><VAST version="3.0"></VAST>

// @redirect noopvast-4.0 aliases=noop-vast4.xml mime=text/xml
<?xml version="1.0" encoding="UTF-8"?><VAST version="4.0"></VAST>

// @redirect noopvmap-1.0 aliases=noop-vmap1.xml,noop-vmap1.0.xml mime=text/xml
<?xml version="1.0" encoding="UTF-8"?><vmap:VMAP xmlns:vmap="http://www.iab.net/videosuite/vmap" version="1.0"></vmap:VMAP>
