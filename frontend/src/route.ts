import { categoryColour, currentMode, fixes, heading, latest, metric, type Flight, type FlightEvent, type FlightLog, type Point } from './model';

export const scale = ['#718aff','#639ff8','#59bafa','#55d4df','#58dfc4','#8be9a2','#b5e67b','#e8e86a','#ffca63','#ff9c62','#f47c79'];
export interface Route { a: Point; b: Point; colour: string }
export interface Marker { point: Point; label: string; colour: string; time?: number }
export interface Direction { point: Point; angle: number }
export interface SceneData {
  points: Point[]; edges: Route[]; raw: Route[]; markers: Marker[]; directions: Direction[];
  projection: boolean; layer: string; terrain: boolean; light: boolean;
}
export interface Legend { title: string; min?: string; max?: string; categories?: [string,string][] }
export interface ColourData { edges: Route[]; legend: Legend }

export function colourRoute(log: FlightLog, flight: Flight, points: Point[], mode: string): ColourData {
  const gnss = log.series[`gnss:${flight.primary_gnss}`]?.rows;
  const pack = Object.keys(flight.battery)[0];
  const battery = log.series[`battery:${pack}`]?.rows;
  const speed = log.series.speed?.rows;
  const relative = points.some(p => p[4] != null);
  const options: Record<string, [string,string,(point: Point) => number | string | null]> = {
    alt:[relative?'Altitude above home':'Altitude MSL','m',p => relative ? p[4] : p[3]],
    speed:['Ground speed','m/s',p => latest(speed,p[0])?.[1] ?? null],
    climb:['Vertical speed','m/s',p => latest(speed,p[0])?.[2] ?? null],
    mode:['Flight mode','',p => currentMode(flight,p[0])],
    fix:['GNSS fix','',p => {const fix = latest(gnss,p[0])?.[1]; return fix == null ? null : fixes[fix] ?? String(fix);}],
    battery:[pack == null?'Battery voltage':`Battery ${Number(pack)+1} voltage`,'V',p => latest(battery,p[0])?.[1] ?? null],
    time:['Elapsed time','s',p => p[0]],
  };
  const [title,unit,pick] = options[mode] ?? options.alt;
  const values = points.map(pick);
  let min = Infinity, max = -Infinity;
  for (const value of values) if (typeof value === 'number') { min = Math.min(min,value); max = Math.max(max,value); }
  const categories = [...new Set(values.filter((v): v is string => typeof v === 'string'))].map(v => [v,categoryColour(v)] as [string,string]);
  const colour = (value: number | string | null) => {
    if (value == null) return '#9caebe';
    if (typeof value === 'string') return categoryColour(value);
    return scale[max === min ? 5 : Math.round((value-min)/(max-min)*(scale.length-1))];
  };
  const numeric = Number.isFinite(min);
  return {edges: edges(points, ix => colour(values[ix])),
    legend:{title, ...(numeric ? {min:metric(min,unit),max:metric(max,unit)} : {}),
      categories:[...categories,...(values.includes(null) || (!numeric && !categories.length) ? [['Unavailable','#9caebe'] as [string,string]] : [])]}};
}

export function edges(points: Point[], colour: string | ((ix: number) => string)): Route[] {
  const result: Route[] = [];
  for (let ix=1; ix<points.length; ix++) {
    if (points[ix-1][6] === points[ix][6]) {
      result.push({a:points[ix-1],b:points[ix],colour:typeof colour === 'string'? colour : colour(ix-1)});
    }
  }
  return result;
}
export function directions(route: Route[]): Direction[] {
  const result: Direction[] = [];
  if (route.length < 3) return result;
  const stride = Math.max(2, Math.floor(route.length / 15));
  for (let ix=stride; ix<route.length; ix+=stride) {
    const {a,b} = route[ix];
    if (Math.abs(a[1]-b[1])+Math.abs(a[2]-b[2]) > 1e-7) result.push({point:a,angle:heading(a,b)});
  }
  return result;
}
export function markers(flight: Flight, points: Point[], events: FlightEvent[], includeEvents: boolean): Marker[] {
  const result: Marker[] = [];
  for (const [point,label,colour] of [[flight.home,'Home','#74aff0'],[flight.takeoff,'Take-off','#5fe1bc'],[flight.landing,'Landing','#f4bb70']] as const) {
    if (!point || point[0] == null || point[1] == null) continue;
    let closest: Point | undefined;
    let error = 1e-8;
    for (const sample of points) {
      const d = Math.abs(sample[1]-point[0])+Math.abs(sample[2]-point[1]);
      if (d < error) { closest = sample; error = d; }
    }
    result.push({point:closest ?? [flight.start_s,point[0],point[1],point[2],null,null,-1],label,colour});
  }
  // Keep each locator at its true position, combining labels when markers overlap.
  for (let index=1; index<result.length; index++) {
    const marker=result[index];
    const near=result.slice(0,index).find(item=>item.label&&
      Math.abs(item.point[1]-marker.point[1])+Math.abs(item.point[2]-marker.point[2])<.000035);
    if (near) { near.label+=` / ${marker.label}`; marker.label=''; }
  }
  if (includeEvents) {
    for (const event of events) {
      if (event.point && (event.severity !== 'info' || ['arming','failsafe','EKF','take-off','landing'].includes(event.type))) {
        result.push({point:event.point,label:event.description,colour:event.severity === 'error' ? '#ff827d' : '#efc57d',time:event.time_s});
      }
    }
  }
  return result;
}
