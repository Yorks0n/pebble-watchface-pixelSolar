/* eslint-disable no-mixed-operators */
(function() {
  'use strict';

  var AstroToolkit = (function() {
    var PI = Math.PI;
    var rad = PI / 180;
    var dayMs = 86400000;
    var J1970 = 2440588;
    var J2000 = 2451545;
    var e = rad * 23.4397;

    function toJulian(date) {
      return date.valueOf() / dayMs - 0.5 + J1970;
    }

    function fromJulian(j) {
      return new Date((j + 0.5 - J1970) * dayMs);
    }

    function toDays(date) {
      return toJulian(date) - J2000;
    }

    function rightAscension(l, b) {
      return Math.atan2(Math.sin(l) * Math.cos(e) - Math.tan(b) * Math.sin(e), Math.cos(l));
    }

    function declination(l, b) {
      return Math.asin(Math.sin(b) * Math.cos(e) + Math.cos(b) * Math.sin(e) * Math.sin(l));
    }

    function azimuth(H, phi, dec) {
      return Math.atan2(Math.sin(H), Math.cos(H) * Math.sin(phi) - Math.tan(dec) * Math.cos(phi));
    }

    function altitude(H, phi, dec) {
      return Math.asin(Math.sin(phi) * Math.sin(dec) + Math.cos(phi) * Math.cos(dec) * Math.cos(H));
    }

    function siderealTime(d, lw) {
      return rad * (280.16 + 360.9856235 * d) - lw;
    }

    function solarMeanAnomaly(d) {
      return rad * (357.5291 + 0.98560028 * d);
    }

    function eclipticLongitude(M) {
      var C = rad * (1.9148 * Math.sin(M) + 0.02 * Math.sin(2 * M) + 0.0003 * Math.sin(3 * M));
      var P = rad * 102.9372;
      return M + C + P + PI;
    }

    function sunCoords(d) {
      var M = solarMeanAnomaly(d);
      var L = eclipticLongitude(M);
      return {
        dec: declination(L, 0),
        ra: rightAscension(L, 0)
      };
    }

    function solarTransit(ds, M, L) {
      return J2000 + ds + 0.0053 * Math.sin(M) - 0.0069 * Math.sin(2 * L);
    }

    function hourAngle(h, phi, d) {
      return Math.acos((Math.sin(h) - Math.sin(phi) * Math.sin(d)) / (Math.cos(phi) * Math.cos(d)));
    }

    function getSunTimes(date, lat, lng) {
      var lw = rad * -lng;
      var phi = rad * lat;
      var d = toDays(date);
      var J0 = 0.0009;
      var n = Math.round(d - J0 - lw / (2 * PI));
      var ds = n + J0 + lw / (2 * PI);
      var M = solarMeanAnomaly(ds);
      var L = eclipticLongitude(M);
      var dec = declination(L, 0);
      var Jtransit = solarTransit(ds, M, L);
      var h0 = rad * -0.833;
      var w0 = hourAngle(h0, phi, dec);
      var Jrise = Jtransit - w0 / (2 * PI);
      var Jset = Jtransit + w0 / (2 * PI);
      return {
        sunrise: fromJulian(Jrise),
        sunset: fromJulian(Jset)
      };
    }

    return {
      getSunTimes: getSunTimes
    };
  })();

  var REFRESH_INTERVAL_MS = 60 * 60 * 1000;
  var refreshTimeout = null;
  var DEFAULT_COORDS = {
    latitude: 31.2304,
    longitude: 121.4737
  };

  function minutesSinceMidnight(date) {
    if(!date || isNaN(date.getTime())) {
      return -1;
    }
    var minutes = date.getHours() * 60 + date.getMinutes();
    minutes = ((minutes % 1440) + 1440) % 1440;
    return minutes;
  }

  function sendTimes(payload) {
    Pebble.sendAppMessage(payload, function() {
      console.log('Sent times: ' + JSON.stringify(payload));
    }, function(err) {
      console.log('AppMessage send failed: ' + JSON.stringify(err));
    });
  }

  function scheduleRefresh() {
    if(refreshTimeout) {
      clearTimeout(refreshTimeout);
    }
    refreshTimeout = setTimeout(requestAstronomyUpdate, REFRESH_INTERVAL_MS);
  }

  function buildPayload(data) {
    var dict = {};
    dict.SUNRISE_MINUTES = minutesSinceMidnight(data.sunrise);
    dict.SUNSET_MINUTES = minutesSinceMidnight(data.sunset);
    return dict;
  }

  function computeAstronomy(coords) {
    var now = new Date();
    var sun = AstroToolkit.getSunTimes(now, coords.latitude, coords.longitude);
    return {
      sunrise: sun.sunrise,
      sunset: sun.sunset
    };
  }

  function sendAstronomyForCoords(coords) {
    var astro = computeAstronomy(coords);
    console.log('Astronomy for lat ' + coords.latitude + ', lon ' + coords.longitude +
                ': sunrise=' + astro.sunrise + ', sunset=' + astro.sunset);
    sendTimes(buildPayload(astro));
  }

  function handleLocationSuccess(pos) {
    scheduleRefresh();
    sendAstronomyForCoords(pos.coords);
  }

  function handleLocationError(err) {
    console.log('Location error: ' + JSON.stringify(err));
    scheduleRefresh();
    sendAstronomyForCoords(DEFAULT_COORDS);
  }

  function requestAstronomyUpdate() {
    if(!navigator.geolocation) {
      handleLocationError({ message: 'Geolocation unavailable' });
      return;
    }

    navigator.geolocation.getCurrentPosition(handleLocationSuccess, handleLocationError, {
      timeout: 15000,
      maximumAge: 10 * 60 * 1000,
      enableHighAccuracy: true
    });
  }

  Pebble.addEventListener('ready', function() {
    sendAstronomyForCoords(DEFAULT_COORDS);
    requestAstronomyUpdate();
  });

  Pebble.addEventListener('appmessage', function(e) {
    if(e && e.payload && e.payload.REQUEST_UPDATE) {
      requestAstronomyUpdate();
    }
  });
})();
