export type Row = (number | null)[];
export type Point = [number, number, number, number | null, number | null, number | null, number];
export interface Series { label: string; fields: string[]; rows: Row[] }
export interface Mode { start_s: number; end_s: number; mode: string }
export interface FlightEvent {
  time_s: number; type: string; severity: string; description: string; source: string;
  original: Record<string, unknown>; point?: Point;
}
export interface Battery {
  start_v: number | null; end_v: number | null; min_v: number | null; max_a: number | null;
  avg_a: number | null; capacity_mah: number | null; energy_wh: number | null;
}
export interface Gnss {
  fix_percent: Record<string, number>; coverage_percent: number | null; last_fix: number | null;
  max_satellites: number | null; min_hdop: number | null; rtk_float: boolean | null; rtk_fixed: boolean | null;
}
export interface Flight {
  label: string; start_s: number; end_s: number; source: string; armed_s: number | null; airborne_s: number | null;
  distance_m: number | null; max_home_distance_m: number | null; max_home_alt_m: number | null;
  max_agl_alt_m: number | null; max_msl_alt_m: number | null; max_speed_mps: number | null; avg_speed_mps: number | null;
  max_climb_mps: number | null; max_descent_mps: number | null; home: Row | null; takeoff: Row | null; landing: Row | null;
  modes: Mode[]; mode_time_s: Record<string, number>; battery: Record<string, Battery>; gnss: Record<string, Gnss>;
  gnss_basis: string; primary_gnss: number | null;
}
export interface FlightLog {
  metadata: {
    filename: string; size_bytes: number; duration_s: number; start_utc: string | null; end_utc: string | null;
    vehicle: string | null; firmware: string | null; hardware: string | null; flight_count: number | null;
    primary_track: string | null; speed_source: string; records: number;
  };
  warnings: string[]; overview: Flight; flights: Flight[]; tracks: Record<string, Series>; series: Record<string, Series>;
  events: FlightEvent[];
  parameters: Record<string, { time_s: number | null; value: number; default: number | null }[]>;
  messages: { name: string; id: number; count: number; fields: string[]; instance_field: string | null; units: Record<string, string> }[];
}
export interface Preferences {
  version: string; tiles: string; online: boolean; theme: 'dark' | 'light'; rail: string; speed: string;
  maps: Record<string, boolean>; attributions: Record<string, string>; error?: string;
}
export interface Job {
  id: number; phase: 'idle' | 'loading' | 'ready' | 'error' | 'cancelled';
  fraction: number; name: string; error: string; analysis_s: number;
}
export interface Bridge {
  choose(): Promise<void>; status(): Promise<Job>; cancel(): Promise<void>; data(job: number): Promise<FlightLog | null>;
  preferences(): Promise<Preferences>; set_preference(key: string, value: string | boolean): Promise<Preferences>;
  choose_map(layer: string): Promise<Preferences>; clear_map(layer: string): Promise<Preferences>;
  save(format: string, flight: number, series: string): Promise<void>;
  export_state(): Promise<{phase: string; message: string}>;
  report_ready(opened: boolean, renderer: string): Promise<void>;
}
declare global { interface Window { pywebview?: { api: Bridge } } }

export const fixes: Record<number, string> = {
  0:'No receiver', 1:'No fix', 2:'2D', 3:'3D', 4:'DGPS', 5:'RTK float', 6:'RTK fixed', 7:'Static', 8:'PPP',
};
const palette = ['#71d8bf', '#6aadeb', '#f3bc64', '#d299f8', '#f39691', '#afce76', '#7ecee3', '#e3a772'];
export function categoryColour(name: string): string {
  if (name === 'Unknown') return '#a4b2c0';
  const hash = [...name].reduce((value, character) => (value * 31 + character.charCodeAt(0)) >>> 0, 0);
  return palette[hash % palette.length];
}
export function elapsed(seconds: number | null | undefined): string {
  if (seconds == null || !Number.isFinite(seconds)) return '—';
  const value = Math.max(0, Math.floor(seconds));
  const part = (x: number) => String(x).padStart(2, '0');
  const hours = Math.floor(value / 3600);
  return [hours ? part(hours) : '', part(Math.floor(value / 60) % 60), part(value % 60)].filter(Boolean).join(':');
}
export function metric(value: number | null | undefined, unit = '', decimals = 1): string {
  if (value == null || !Number.isFinite(value)) return '—';
  return `${value.toLocaleString(undefined, {maximumFractionDigits:decimals})}${unit ? ' ' + unit : ''}`;
}
export function utcLabel(start: string | null, seconds: number): string {
  return start ? new Date(Date.parse(start) + seconds * 1000).toISOString().replace('T', ' ').slice(0, 19) + ' UTC' : '';
}
export function after(rows: Row[], time: number): number {
  let lo = 0, hi = rows.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (Number(rows[mid][0]) <= time) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}
export function latest(rows: Row[] | undefined, time: number, age = 5): Row | undefined {
  if (!rows?.length) return;
  const row = rows[after(rows, time) - 1];
  if (row && time - Number(row[0]) <= age) return row;
}
export function scopeRows(rows: Row[], flight: Flight): Row[] {
  return rows.slice(after(rows, flight.start_s - 1e-8), after(rows, flight.end_s));
}
export function at(rows: Point[], time: number): Point | undefined {
  const ix = after(rows, time);
  const a = rows[ix - 1], b = rows[ix];
  if (!a) return;
  if (!b || a[6] !== b[6]) return time - a[0] <= 1 ? a : undefined;
  const fraction = (time - a[0]) / (b[0] - a[0]);
  const lerp = (x: number | null, y: number | null) => x == null || y == null ? null : x + fraction * (y - x);
  const longitude = a[2] + fraction * wrapLongitude(b[2] - a[2]);
  return [time, lerp(a[1], b[1]) ?? a[1], wrapLongitude(longitude), lerp(a[3], b[3]), lerp(a[4], b[4]), lerp(a[5], b[5]), a[6]];
}
export const wrapLongitude = (degrees: number) => ((degrees + 180) % 360 + 360) % 360 - 180;
export const currentMode = (flight: Flight, time: number) => flight.modes.find(mode => mode.start_s <= time && time < mode.end_s)?.mode ??
  (time === flight.end_s ? flight.modes.at(-1)?.mode : undefined) ?? 'Unknown';

export function heading(a: Point, b: Point): number {
  const rad = Math.PI / 180, p = a[1] * rad, q = b[1] * rad, delta = wrapLongitude(b[2] - a[2]) * rad;
  return Math.atan2(Math.sin(delta) * Math.cos(q), Math.cos(p) * Math.sin(q) - Math.sin(p) * Math.cos(q) * Math.cos(delta));
}
