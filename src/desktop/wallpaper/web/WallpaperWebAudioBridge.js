// WhaleDesK web wallpaper audio & Wallpaper Engine compatibility bridge.
//
// Injected into every web wallpaper by WebDesktopSurfaceChild. Hand-authored web
// content is the only consumer: the AI/skill authoring path never produces web
// content, so this API exists for users writing their own HTML or running
// Wallpaper Engine compatible web wallpapers.
//
// The contract is deliberately one-directional and closed:
//   * host -> page: audio frames, user properties, pause state, and media metadata
//   * page -> host: nothing. The page cannot ask the host to do anything.
//
// That is not a limitation of WebView2, it is the security posture: the web surface
// already denies navigation, dev tools, context menus, new windows and every
// permission request. Exposing a callable host surface would undo that, so the only
// thing the page gets is data.
//
// `window.chrome.webview` is the transport; this shim is the stable API in front of
// it, so the transport can change without breaking authored content.

(function () {
  "use strict";

  // Guard against double injection. AddScriptToExecuteOnDocumentCreated runs on
  // every navigation and every iframe, so a naive shim would register the message
  // listener twice and deliver every frame twice.
  if (typeof window === "undefined" || !window) return;
  if (window.wallpaper && window.wallpaper.__whaledeskBridge) return;

  var BRIDGE_VERSION = 1;
  var BAND_COUNT = 5;
  var SPECTRUM_COUNT = 16;
  var WE_STEREO_COUNT = 128;

  var listeners = [];
  var weAudioListeners = [];
  var mediaPropListeners = [];
  var mediaPlaybackListeners = [];
  var propertyListener = null;
  var attached = false;

  // Clamp into [0, 1] and treat anything that is not a finite number as silence.
  function unit(value) {
    if (typeof value !== "number" || !isFinite(value)) return 0;
    if (value < 0) return 0;
    if (value > 1) return 1;
    return value;
  }

  // Returns null only when the array is the wrong shape (missing, wrong length, not
  // array-like). Individual bad *values* are coerced by unit(), not rejected.
  function numericArray(value, expectedLength) {
    if (!value || typeof value.length !== "number" || value.length !== expectedLength) return null;
    var out = [];
    for (var i = 0; i < expectedLength; ++i) out.push(unit(value[i]));
    return out;
  }

  // Upsample 16-bin spectrum to Wallpaper Engine's standard 128-bin [L0..63, R0..63] layout.
  function expandStereo128(spectrum16) {
    var out = new Array(WE_STEREO_COUNT);
    var half = 64;
    var maxSrc = spectrum16.length - 1;
    for (var i = 0; i < half; ++i) {
      var pos = (i / (half - 1)) * maxSrc;
      var lo = pos | 0;
      var hi = lo < maxSrc ? lo + 1 : maxSrc;
      var frac = pos - lo;
      var val = unit(spectrum16[lo] * (1 - frac) + spectrum16[hi] * frac);
      out[i] = val;
      out[half + i] = val;
    }
    return out;
  }

  // Normalise a raw host frame into the documented shape. Returns null when the
  // frame is not an audio frame at all, which the caller treats as "drop silently".
  function normalizeFrame(data) {
    if (!data || typeof data !== "object") return null;
    if (data.type !== "audio") return null;
    var raw = data.frame;
    if (!raw || typeof raw !== "object") return null;

    var bands = numericArray(raw.bands, BAND_COUNT);
    if (!bands) return null;
    var spectrum = numericArray(raw.spectrum, SPECTRUM_COUNT);
    if (!spectrum) return null;

    return {
      level: unit(raw.level),
      bands: bands,
      spectrum: spectrum,
      beat: raw.beat === true
    };
  }

  function dispatchAudio(frame) {
    var snapshot = listeners.slice();
    for (var i = 0; i < snapshot.length; ++i) {
      try {
        snapshot[i](frame);
      } catch (error) {
        // Isolate broken author listeners.
      }
    }
    if (weAudioListeners.length > 0) {
      var stereo = expandStereo128(frame.spectrum);
      var weSnap = weAudioListeners.slice();
      for (var j = 0; j < weSnap.length; ++j) {
        try {
          weSnap[j](stereo.slice());
        } catch (error) {
          // Isolate broken author listeners.
        }
      }
    }
  }

  function dispatchNonAudio(data) {
    if (!data || typeof data !== "object") return;
    if (data.type === "properties" && data.properties && typeof data.properties === "object") {
      if (propertyListener && typeof propertyListener.applyUserProperties === "function") {
        try {
          propertyListener.applyUserProperties(data.properties);
        } catch (error) {}
      }
      return;
    }
    if (data.type === "generalProperties" && data.properties && typeof data.properties === "object") {
      if (propertyListener && typeof propertyListener.applyGeneralProperties === "function") {
        try {
          propertyListener.applyGeneralProperties(data.properties);
        } catch (error) {}
      }
      return;
    }
    if (data.type === "paused") {
      if (propertyListener && typeof propertyListener.setPaused === "function") {
        try {
          propertyListener.setPaused(data.paused === true);
        } catch (error) {}
      }
      return;
    }
    if (data.type === "mediaProperties" && data.properties && typeof data.properties === "object") {
      var propSnap = mediaPropListeners.slice();
      for (var i = 0; i < propSnap.length; ++i) {
        try {
          propSnap[i](data.properties);
        } catch (error) {}
      }
      return;
    }
    if (data.type === "mediaPlayback") {
      var state = typeof data.state === "number" && isFinite(data.state) ? data.state : 0;
      var playSnap = mediaPlaybackListeners.slice();
      for (var k = 0; k < playSnap.length; ++k) {
        try {
          playSnap[k]({ state: state });
        } catch (error) {}
      }
    }
  }

  function onMessage(event) {
    var data = event && event.data;
    var frame = normalizeFrame(data);
    if (frame) {
      dispatchAudio(frame);
      return;
    }
    dispatchNonAudio(data);
  }

  function attach() {
    if (attached) return;
    var transport = window.chrome && window.chrome.webview;
    if (!transport || typeof transport.addEventListener !== "function") return;
    transport.addEventListener("message", onMessage);
    attached = true;
  }

  function registerAudioListener(listener) {
    if (typeof listener !== "function") {
      throw new TypeError("wallpaper.registerAudioListener expects a function");
    }
    if (listeners.indexOf(listener) !== -1) {
      return function () {};
    }
    listeners.push(listener);
    attach();

    var removed = false;
    return function unsubscribe() {
      if (removed) return;
      removed = true;
      var index = listeners.indexOf(listener);
      if (index !== -1) listeners.splice(index, 1);
    };
  }

  function registerWeAudioListener(listener) {
    if (typeof listener !== "function") {
      throw new TypeError("wallpaperRegisterAudioListener expects a function");
    }
    if (weAudioListeners.indexOf(listener) === -1) {
      weAudioListeners.push(listener);
    }
    attach();
  }

  function registerMediaPropertiesListener(listener) {
    if (typeof listener !== "function") {
      throw new TypeError("wallpaperRegisterMediaPropertiesListener expects a function");
    }
    if (mediaPropListeners.indexOf(listener) === -1) {
      mediaPropListeners.push(listener);
    }
    attach();
  }

  function registerMediaPlaybackListener(listener) {
    if (typeof listener !== "function") {
      throw new TypeError("wallpaperRegisterMediaPlaybackListener expects a function");
    }
    if (mediaPlaybackListeners.indexOf(listener) === -1) {
      mediaPlaybackListeners.push(listener);
    }
    attach();
  }

  window.wallpaper = {
    __whaledeskBridge: true,
    version: BRIDGE_VERSION,
    bandCount: BAND_COUNT,
    spectrumCount: SPECTRUM_COUNT,
    registerAudioListener: registerAudioListener
  };

  // Wallpaper Engine compatible read-only globals (WE-C5).
  window.wallpaperRegisterAudioListener = registerWeAudioListener;
  window.wallpaperRegisterMediaPropertiesListener = registerMediaPropertiesListener;
  window.wallpaperRegisterMediaPlaybackListener = registerMediaPlaybackListener;
  window.wallpaperMediaIntegration = {
    PLAYBACK_STOPPED: 0,
    PLAYBACK_PLAYING: 1,
    PLAYBACK_PAUSED: 2
  };

  if (typeof Object !== "undefined" && typeof Object.defineProperty === "function") {
    if (window.wallpaperPropertyListener && typeof window.wallpaperPropertyListener === "object") {
      propertyListener = window.wallpaperPropertyListener;
    }
    Object.defineProperty(window, "wallpaperPropertyListener", {
      configurable: true,
      enumerable: true,
      get: function () { return propertyListener; },
      set: function (value) {
        propertyListener = value && typeof value === "object" ? value : null;
        if (propertyListener) attach();
      }
    });
  }
})();
