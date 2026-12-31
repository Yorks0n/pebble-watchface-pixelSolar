const MessageKeys = require('message_keys');

// Set to true only for emulator testing; keep false for production builds.
const FORCE_SHANGHAI_LOCATION = false;
const SHANGHAI_COORDS = Object.freeze({
  latitude: 31.2304,
  longitude: 121.4737,
});

const LOCATION_SCALE = 1000000;
const CACHE_KEY = 'pixelSolar_last_loc_v1';
const GEO_MAX_AGE_MS = 30 * 60 * 1000;
const CHANGE_THRESHOLD_E6 = 5000; // ~0.005 deg (~550 m)

let pendingRequest = false;

function readCachedLocation() {
  try {
    const raw = localStorage.getItem(CACHE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw);
    if (typeof parsed.latE6 === 'number' && typeof parsed.lonE6 === 'number') {
      return parsed;
    }
  } catch (e) {
    // Ignore corrupt storage
  }
  return null;
}

function writeCachedLocation(latE6, lonE6) {
  try {
    localStorage.setItem(CACHE_KEY, JSON.stringify({
      latE6: latE6,
      lonE6: lonE6,
      ts: Date.now(),
    }));
  } catch (e) {
    // Ignore storage quota errors
  }
}

function sendLocationE6(latE6, lonE6) {
  const payload = {};
  payload[MessageKeys.LatitudeE6] = latE6;
  payload[MessageKeys.LongitudeE6] = lonE6;

  Pebble.sendAppMessage(payload, () => {
    console.log(`Sent location latE6=${latE6}, lonE6=${lonE6}`);
  }, (err) => {
    console.log(`Location send failed: ${err && err.error ? err.error.message : 'unknown'}`);
  });
}

function handleCoords(lat, lon, forceSend) {
  const latE6 = Math.round(lat * LOCATION_SCALE);
  const lonE6 = Math.round(lon * LOCATION_SCALE);
  const cached = readCachedLocation();

  const moved = !cached ||
    Math.abs(latE6 - cached.latE6) > CHANGE_THRESHOLD_E6 ||
    Math.abs(lonE6 - cached.lonE6) > CHANGE_THRESHOLD_E6;

  writeCachedLocation(latE6, lonE6);

  if (forceSend || moved) {
    sendLocationE6(latE6, lonE6);
  }
}

function requestLocation(forceSend, bypassGeoCache) {
  if (FORCE_SHANGHAI_LOCATION) {
    handleCoords(SHANGHAI_COORDS.latitude, SHANGHAI_COORDS.longitude, true);
    return;
  }

  if (pendingRequest) {
    return;
  }

  const cached = readCachedLocation();
  if (!navigator || !navigator.geolocation) {
    if (cached && forceSend) {
      sendLocationE6(cached.latE6, cached.lonE6);
    }
    return;
  }

  pendingRequest = true;
  navigator.geolocation.getCurrentPosition((pos) => {
    pendingRequest = false;
    handleCoords(pos.coords.latitude, pos.coords.longitude, forceSend);
  }, (err) => {
    pendingRequest = false;
    console.log(`Location error: ${err.code} ${err.message}`);
    if (cached && forceSend) {
      sendLocationE6(cached.latE6, cached.lonE6);
    }
  }, {
    timeout: 15000,
    maximumAge: bypassGeoCache ? 0 : GEO_MAX_AGE_MS,
    enableHighAccuracy: false,
  });
}

Pebble.addEventListener('ready', () => {
  // On launch, check coarse OS location and sync with watch (watch skips flash write if unchanged).
  requestLocation(true, false);
});

Pebble.addEventListener('appmessage', (event) => {
  if (event && event.payload && event.payload[MessageKeys.RequestSunData]) {
    const forceSend = event.payload[MessageKeys.RequestSunData] === 2;
    requestLocation(forceSend, true);
  }
});
