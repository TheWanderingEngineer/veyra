// The fixed web services of the Dashboard's weather, currency and crypto widgets (WRK-005): their addresses and
// what their answers mean. No keys, no accounts; the browser fetches (dashboard.fetch) and the page only reads.
//   Weather    Open-Meteo (api.open-meteo.com; places: geocoding-api.open-meteo.com)
//   Currency   Frankfurter (api.frankfurter.dev): the European Central Bank's daily reference rates
//   Crypto     Coinbase's public spot price (api.coinbase.com/v2/prices/<coin>-<fiat>/spot)
// Pure (unit tested in tests/dashboard.test.mjs); no imports.

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const nums = (v: unknown): number[] => (Array.isArray(v) ? v.map((x) => (typeof x === 'number' ? x : NaN)) : []);
const strs = (v: unknown): string[] => (Array.isArray(v) ? v.map((x) => (typeof x === 'string' ? x : '')) : []);
const n = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : NaN);

// ---------------------------------------------------------------- weather

export type Sky = 'clear' | 'partly' | 'cloudy' | 'fog' | 'drizzle' | 'rain' | 'snow' | 'storm';

/** WMO weather interpretation code (Open-Meteo weather_code) -> sky and words. */
export function weatherCode(code: number): { sky: Sky; label: string } {
  if (code === 0) return { sky: 'clear', label: 'Clear' };
  if (code === 1) return { sky: 'clear', label: 'Mostly clear' };
  if (code === 2) return { sky: 'partly', label: 'Partly cloudy' };
  if (code === 3) return { sky: 'cloudy', label: 'Overcast' };
  if (code === 45 || code === 48) return { sky: 'fog', label: 'Fog' };
  if (code >= 51 && code <= 55) return { sky: 'drizzle', label: 'Drizzle' };
  if (code === 56 || code === 57) return { sky: 'drizzle', label: 'Freezing drizzle' };
  if (code === 61) return { sky: 'rain', label: 'Light rain' };
  if (code === 63) return { sky: 'rain', label: 'Rain' };
  if (code === 65) return { sky: 'rain', label: 'Heavy rain' };
  if (code === 66 || code === 67) return { sky: 'rain', label: 'Freezing rain' };
  if (code === 71) return { sky: 'snow', label: 'Light snow' };
  if (code === 73) return { sky: 'snow', label: 'Snow' };
  if (code === 75) return { sky: 'snow', label: 'Heavy snow' };
  if (code === 77) return { sky: 'snow', label: 'Snow grains' };
  if (code >= 80 && code <= 82) return { sky: 'rain', label: code === 82 ? 'Violent showers' : 'Showers' };
  if (code === 85 || code === 86) return { sky: 'snow', label: 'Snow showers' };
  if (code === 95) return { sky: 'storm', label: 'Thunderstorm' };
  if (code === 96 || code === 99) return { sky: 'storm', label: 'Thunderstorm, hail' };
  return { sky: 'cloudy', label: '—' };
}

export function forecastUrl(lat: number, lon: number, imperial: boolean): string {
  const q = [
    `latitude=${lat.toFixed(4)}`,
    `longitude=${lon.toFixed(4)}`,
    'current=temperature_2m,apparent_temperature,weather_code,is_day,wind_speed_10m,relative_humidity_2m',
    'hourly=temperature_2m,weather_code,precipitation_probability,is_day',
    'daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max',
    'timezone=auto',
    'forecast_days=7',
  ];
  if (imperial) q.push('temperature_unit=fahrenheit', 'wind_speed_unit=mph');
  return `https://api.open-meteo.com/v1/forecast?${q.join('&')}`;
}

export function geocodeUrl(query: string, language = 'en'): string {
  const lang = /^[a-z]{2}$/.test(language) ? language : 'en';
  return `https://geocoding-api.open-meteo.com/v1/search?name=${encodeURIComponent(query.trim())}&count=6&language=${lang}&format=json`;
}

export interface Place {
  name: string;
  region: string;
  lat: number;
  lon: number;
}

export function parseGeocode(v: unknown): Place[] {
  if (!isObj(v) || !Array.isArray(v.results)) return [];
  return v.results
    .filter(isObj)
    .map((r) => ({
      name: typeof r.name === 'string' ? r.name.slice(0, 80) : '',
      region: [r.admin1, r.country].filter((x) => typeof x === 'string' && x).join(', ').slice(0, 80),
      lat: n(r.latitude),
      lon: n(r.longitude),
    }))
    .filter((p) => p.name && Number.isFinite(p.lat) && Number.isFinite(p.lon));
}

export interface Forecast {
  /** The place's local time of the reading, "2026-12-08T14:15". */
  time: string;
  temp: number;
  feels: number;
  code: number;
  day: boolean;
  wind: number;
  humidity: number;
  units: { temp: string; wind: string };
  hours: { time: string; temp: number; code: number; rain: number; day: boolean }[];
  days: { date: string; max: number; min: number; code: number; rain: number }[];
}

/** An Open-Meteo forecast answer: now, the next 12 hours from now, the next 6 days from today. null if malformed. */
export function parseForecast(v: unknown): Forecast | null {
  if (!isObj(v) || !isObj(v.current)) return null;
  const c = v.current;
  const time = typeof c.time === 'string' ? c.time : '';
  const temp = n(c.temperature_2m);
  if (!time || !Number.isFinite(temp)) return null;
  const cu = isObj(v.current_units) ? v.current_units : {};
  const hours: Forecast['hours'] = [];
  if (isObj(v.hourly)) {
    const t = strs(v.hourly.time);
    const tt = nums(v.hourly.temperature_2m);
    const cc = nums(v.hourly.weather_code);
    const rr = nums(v.hourly.precipitation_probability);
    const dd = nums(v.hourly.is_day);
    // The hour that contains "now", then the next ones.
    const hourNow = time.slice(0, 13);
    let start = t.findIndex((x) => x.slice(0, 13) >= hourNow);
    if (start < 0) start = t.length;
    for (let i = start + 1; i < t.length && hours.length < 12; i++) {
      if (Number.isFinite(tt[i]!)) hours.push({ time: t[i]!, temp: tt[i]!, code: cc[i] ?? NaN, rain: rr[i] ?? NaN, day: dd[i] !== 0 });
    }
  }
  const days: Forecast['days'] = [];
  if (isObj(v.daily)) {
    const t = strs(v.daily.time);
    const mx = nums(v.daily.temperature_2m_max);
    const mn = nums(v.daily.temperature_2m_min);
    const cc = nums(v.daily.weather_code);
    const rr = nums(v.daily.precipitation_probability_max);
    const today = time.slice(0, 10);
    for (let i = 0; i < t.length && days.length < 6; i++) {
      if (t[i]! >= today && Number.isFinite(mx[i]!)) days.push({ date: t[i]!, max: mx[i]!, min: mn[i] ?? NaN, code: cc[i] ?? NaN, rain: rr[i] ?? NaN });
    }
  }
  return {
    time,
    temp,
    feels: n(c.apparent_temperature),
    code: n(c.weather_code),
    day: c.is_day !== 0,
    wind: n(c.wind_speed_10m),
    humidity: n(c.relative_humidity_2m),
    units: {
      temp: typeof cu.temperature_2m === 'string' ? cu.temperature_2m : '°C',
      wind: typeof cu.wind_speed_10m === 'string' ? cu.wind_speed_10m : 'km/h',
    },
    hours,
    days,
  };
}

// ---------------------------------------------------------------- currencies

/** The currencies Frankfurter knows (the ECB reference rates). */
export const CURRENCIES = [
  'AUD', 'BGN', 'BRL', 'CAD', 'CHF', 'CNY', 'CZK', 'DKK', 'EUR', 'GBP', 'HKD', 'HUF', 'IDR', 'ILS', 'INR', 'ISK',
  'JPY', 'KRW', 'MXN', 'MYR', 'NOK', 'NZD', 'PHP', 'PLN', 'RON', 'SEK', 'SGD', 'THB', 'TRY', 'USD', 'ZAR',
] as const;

export const ratesUrl = (base: string, targets: readonly string[]) =>
  `https://api.frankfurter.dev/v1/latest?base=${encodeURIComponent(base)}&symbols=${targets.map(encodeURIComponent).join(',')}`;

/** {date, rates} of a Frankfurter answer, or null. */
export function parseRates(v: unknown): { date: string; base: string; rates: Record<string, number> } | null {
  if (!isObj(v) || !isObj(v.rates)) return null;
  const rates: Record<string, number> = {};
  for (const [k, x] of Object.entries(v.rates)) if (/^[A-Z]{3}$/.test(k) && Number.isFinite(n(x))) rates[k] = x as number;
  return { date: typeof v.date === 'string' ? v.date : '', base: typeof v.base === 'string' ? v.base : '', rates };
}

// ---------------------------------------------------------------- crypto

export const spotUrl = (coin: string, fiat: string) =>
  `https://api.coinbase.com/v2/prices/${encodeURIComponent(coin)}-${encodeURIComponent(fiat)}/spot`;

/** The amount of a Coinbase spot price answer ({data: {amount: "43012.55", base, currency}}), or NaN. */
export function parseSpot(v: unknown): number {
  if (!isObj(v) || !isObj(v.data)) return NaN;
  const a = v.data.amount;
  const x = typeof a === 'string' ? Number(a) : n(a);
  return Number.isFinite(x) ? x : NaN;
}
