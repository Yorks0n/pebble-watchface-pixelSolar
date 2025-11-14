const MessageKeys = require('message_keys');

const MS_PER_DAY = 86400000;
const DEG_TO_RAD = Math.PI / 180;
const J1970 = 2440588;
const J2000 = 2451545;
const J0 = 0.0009;
const OBLIQUITY = DEG_TO_RAD * 23.4397;
const SOLAR_ALTITUDE = DEG_TO_RAD * -0.833; // sun center altitude for sunrise/set

// TODO: remove this forced location block for production builds.
const FORCE_SHANGHAI_LOCATION = true;
const SHANGHAI_COORDS = Object.freeze({
  latitude: 31.2304,
  longitude: 121.4737,
});

function toJulian(date) {
  return date.valueOf() / MS_PER_DAY - 0.5 + J1970;
}

function fromJulian(j) {
  return new Date((j + 0.5 - J1970) * MS_PER_DAY);
}

function toDays(date) {
  return toJulian(date) - J2000;
}

function solarMeanAnomaly(d) {
  return DEG_TO_RAD * (357.5291 + 0.98560028 * d);
}

function eclipticLongitude(M) {
  const C = DEG_TO_RAD * (1.9148 * Math.sin(M) + 0.02 * Math.sin(2 * M) + 0.0003 * Math.sin(3 * M));
  const P = DEG_TO_RAD * 102.9372;
  return M + C + P + Math.PI;
}

function declination(L, b) {
  return Math.asin(Math.sin(b) * Math.cos(OBLIQUITY) + Math.cos(b) * Math.sin(OBLIQUITY) * Math.sin(L));
}

function hourAngle(h, phi, dec) {
  const numerator = Math.sin(h) - Math.sin(phi) * Math.sin(dec);
  const denominator = Math.cos(phi) * Math.cos(dec);
  let value = numerator / denominator;
  if(value < -1) {
    value = -1;
  } else if(value > 1) {
    value = 1;
  }
  return Math.acos(value);
}

function julianCycle(d, lw) {
  return Math.round(d - J0 - lw / (2 * Math.PI));
}

function approxTransit(Ht, lw, n) {
  return J0 + (Ht + lw) / (2 * Math.PI) + n;
}

function solarTransitJ(ds, M, L) {
  return J2000 + ds + 0.0053 * Math.sin(M) - 0.0069 * Math.sin(2 * L);
}

function calculateSunTimes(date, latitude, longitude) {
  const lw = DEG_TO_RAD * -longitude;
  const phi = DEG_TO_RAD * latitude;
  const d = toDays(date);
  const n = julianCycle(d, lw);
  const ds = approxTransit(0, lw, n);
  const M = solarMeanAnomaly(ds);
  const L = eclipticLongitude(M);
  const dec = declination(L, 0);
  const w = hourAngle(SOLAR_ALTITUDE, phi, dec);

  if(isNaN(w)) {
    return null;
  }

  const Jrise = solarTransitJ(approxTransit(-w, lw, n), M, L);
  const Jset = solarTransitJ(approxTransit(w, lw, n), M, L);

  return {
    sunrise: fromJulian(Jrise),
    sunset: fromJulian(Jset),
  };
}

function minutesSinceMidnight(date) {
  return date.getHours() * 60 + date.getMinutes();
}

function clampMinutes(value) {
  if(isNaN(value)) {
    return -1;
  }
  if(value < 0) {
    return 0;
  }
  const max = 24 * 60 - 1;
  if(value > max) {
    return max;
  }
  return value;
}

function sendSunData(today, tomorrowSunrise) {
  if(!today) {
    console.log('Sun times unavailable');
    return;
  }

  const payload = {};
  payload[MessageKeys.SunriseMinutes] = clampMinutes(minutesSinceMidnight(today.sunrise));
  payload[MessageKeys.SunsetMinutes] = clampMinutes(minutesSinceMidnight(today.sunset));
  if(tomorrowSunrise) {
    payload[MessageKeys.SunriseTomorrowMinutes] = clampMinutes(minutesSinceMidnight(tomorrowSunrise.sunrise));
  }

  Pebble.sendAppMessage(payload, () => {
    console.log('Sun data sent');
  }, (err) => {
    console.log(`Sun data send failed: ${err && err.error && err.error.message}`);
  });
}

function fetchSunDataForCoords(lat, lon) {
  const now = new Date();
  const today = calculateSunTimes(now, lat, lon);
  const tomorrow = calculateSunTimes(new Date(now.getTime() + MS_PER_DAY), lat, lon);
  sendSunData(today, tomorrow);
}

function fetchSunData() {
  if(FORCE_SHANGHAI_LOCATION) {
    console.log('Using Shanghai coordinates for emulator testing (remove before release)');
    fetchSunDataForCoords(SHANGHAI_COORDS.latitude, SHANGHAI_COORDS.longitude);
    return;
  }

  if(!navigator || !navigator.geolocation) {
    console.log('Geolocation unavailable');
    return;
  }

  navigator.geolocation.getCurrentPosition((pos) => {
    fetchSunDataForCoords(pos.coords.latitude, pos.coords.longitude);
  }, (err) => {
    console.log(`Location error: ${err.code} ${err.message}`);
  }, {
    timeout: 15000,
    maximumAge: 60 * 60 * 1000,
    enableHighAccuracy: false,
  });
}

Pebble.addEventListener('ready', () => {
  console.log('JS ready, requesting sun data');
  fetchSunData();
});

Pebble.addEventListener('appmessage', (event) => {
  if(event && event.payload && event.payload[MessageKeys.RequestSunData]) {
    fetchSunData();
  }
});
