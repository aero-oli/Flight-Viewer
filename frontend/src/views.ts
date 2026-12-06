import { elapsed, fixes, metric, utcLabel, type Flight, type FlightEvent, type FlightLog, type Row } from './model';

export const el = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
export const button = (id: string) => el<HTMLButtonElement>(id);
export const select = (id: string) => el<HTMLSelectElement>(id);
export const input = (id: string) => el<HTMLInputElement>(id);
export function node<T extends keyof HTMLElementTagNameMap>(name:T, text?:string): HTMLElementTagNameMap[T] {
  const element=document.createElement(name);
  if(text != null) element.textContent=text;
  return element;
}
export function setOptions(element: HTMLSelectElement, pairs: [string,string][], preferred = element.value): void {
  element.replaceChildren(...pairs.map(([value,label])=>new Option(label,value)));
  if (pairs.some(([key])=>key===preferred)) element.value=preferred;
}
export function pairs(target: HTMLElement, values: [string,string][]): void {
  target.replaceChildren(...values.map(([key,value])=>{
    const div=node('div');div.append(node('dt',key),node('dd',value));return div;
  }));
}
const distance = (value:number|null) => value != null && value>=1000 ? metric(value/1000,'km',2) : metric(value,'m',0);
const position = (value:Row|null) => value ? `${value[0]?.toFixed(6)}, ${value[1]?.toFixed(6)}` : '—';
const available = (value:boolean|null) => value == null?'Unknown':value?'Observed':'Unobserved';

export function inspect(log: FlightLog, flight: Flight): void {
  const metadata=log.metadata;
  el('identity-data').textContent=[metadata.vehicle,metadata.firmware,metadata.start_utc?.slice(0,10)].filter(Boolean).join(' · ');
  const warnings=el('warnings');
  warnings.hidden=!log.warnings.length;
  const list=node('ul');list.append(...log.warnings.map(warning=>node('li',warning)));warnings.replaceChildren(list);
  pairs(el('metrics'),[
    ['Distance',distance(flight.distance_m)],['Max ground speed',metric(flight.max_speed_mps,'m/s')],
    ['Armed',elapsed(flight.armed_s)],['Airborne',elapsed(flight.airborne_s)],
    ['Max above home',metric(flight.max_home_alt_m,'m')],['Max MSL',metric(flight.max_msl_alt_m,'m')],
  ]);
  pairs(el('performance'),[
    ['Maximum distance from home',distance(flight.max_home_distance_m)],['Average ground speed',metric(flight.avg_speed_mps,'m/s')],
    ['Maximum AGL (terrain log)',metric(flight.max_agl_alt_m,'m')],['Maximum climb',metric(flight.max_climb_mps,'m/s')],['Maximum descent',metric(flight.max_descent_mps,'m/s')],
    ['Home',position(flight.home)],['Take-off',position(flight.takeoff)],['Landing',position(flight.landing)],
    ['Position source',metadata.primary_track ?? '—'],['Speed source',metadata.speed_source],
    ['Interval evidence',flight.source],
  ]);
  pairs(el('mode-details'),Object.entries(flight.mode_time_s).map(([key,value])=>[key,elapsed(value)]));
  pairs(el('log-info'),[
    ['Log duration',elapsed(metadata.duration_s)],['File size',metric(metadata.size_bytes/1048576,'MiB',2)],
    ['Records',metric(metadata.records,'',0)],['Flights observed',metric(metadata.flight_count,'',0)],
    ['Start (UTC)',utcLabel(metadata.start_utc,0)||'—'],['End (UTC)',utcLabel(metadata.start_utc,metadata.duration_s)||'—'],
    ['Controller',metadata.hardware??'—'],
  ]);
  const sensors=el('sensors');sensors.replaceChildren();
  for (const [key,battery] of Object.entries(flight.battery)) {
    const dl=node('dl');dl.className='detail-list';
    pairs(dl,[['Starting voltage',metric(battery.start_v,'V')],['Ending voltage',metric(battery.end_v,'V')],
      ['Minimum voltage',metric(battery.min_v,'V')],['Maximum current',metric(battery.max_a,'A')],['Average current',metric(battery.avg_a,'A')],
      ['Consumed capacity',metric(battery.capacity_mah,'mAh',0)],['Consumed energy',metric(battery.energy_wh,'Wh',2)]]);
    sensors.append(node('h4',`Battery ${Number(key)+1}`),dl);
  }
  for (const [key,gps] of Object.entries(flight.gnss)) {
    const dl=node('dl');dl.className='detail-list';
    pairs(dl,[['Basis',flight.gnss_basis],['Fix at last sample',gps.last_fix==null?'—':fixes[gps.last_fix]??String(gps.last_fix)],
      ['Max satellites',metric(gps.max_satellites,'',0)],['Minimum HDOP',metric(gps.min_hdop,'',2)],
      ['RTK float',available(gps.rtk_float)],['RTK fixed',available(gps.rtk_fixed)],['Fix coverage',metric(gps.coverage_percent,'%')],
      ...Object.entries(gps.fix_percent).map(([state,share]):[string,string]=>[fixes[Number(state)]??state,metric(share,'%')])]);
    sensors.append(node('h4',`GNSS ${Number(key)+1}${Number(key)===flight.primary_gnss?' · primary':''}`),dl);
  }
  if (!sensors.childElementCount) sensors.append(node('p','No battery or GNSS messages available.'));
}
function table(target: HTMLElement, columns: string[], rows: (string|HTMLElement)[][], total: number, empty: string, more?: () => void): void {
  target.replaceChildren();
  if (!rows.length) { target.append(node('p',empty));return; }
  const tab=node('table'),head=node('thead'),body=node('tbody'),header=node('tr');
  for (const label of columns) {const th=node('th',label);th.scope='col';header.append(th);}
  head.append(header);
  for (const values of rows) {
    const tr=node('tr');
    for (const value of values) {const td=node('td');td.append(value);tr.append(td);}
    body.append(tr);
  }
  tab.append(head,body);target.append(tab);
  if (rows.length<total && more) { const next=node('button',`Show more · ${rows.length} of ${total}`);next.onclick=more;target.append(next); }
}
export function eventTable(events: FlightEvent[], seek: (time:number)=>void, start: string|null, limit=150): void {
  const query=input('event-query').value.toLowerCase(),severity=select('severity').value,type=select('event-type').value;
  const filtered=events.filter(e=>(!severity||e.severity===severity)&&(!type||e.type===type)&&
    `${e.description} ${e.type} ${JSON.stringify(e.original)}`.toLowerCase().includes(query));
  table(el('event-table'),['Elapsed','Severity','Type','Description / original'],filtered.slice(0,limit).map(event=>{
    const jump=node('button',elapsed(event.time_s));jump.title=utcLabel(start,event.time_s)||'Seek to event';jump.onclick=()=>seek(event.time_s);
    const desc=node('div',event.description);
    if (Object.keys(event.original).length) {
      const detail=node('details');detail.append(node('summary',event.source),node('pre',JSON.stringify(event.original,null,2)));desc.append(detail);
    }
    return [jump,event.severity,event.type,desc];
  }),filtered.length,'No matching events.',()=>eventTable(events,seek,start,limit+150));
}
export function parameterTable(log: FlightLog, limit=150): void {
  const q=input('parameter-query').value.toUpperCase();
  const entries=Object.entries(log.parameters).filter(([key])=>key.toUpperCase().includes(q)).sort(([a],[b])=>a.localeCompare(b));
  table(el('parameter-table'),['Parameter','Last value','Default','Changes'],entries.slice(0,limit).map(([key,history])=>{
    const last=history.at(-1)!;
    const details=node('details');details.append(node('summary',String(history.length)));
    details.append(node('pre',history.map(record=>`${elapsed(record.time_s)}  ${record.value}`).join('\n')));
    return [key,String(last.value),last.default==null?'—':String(last.default),details];
  }),entries.length,'No matching logged parameters.',()=>parameterTable(log,limit+150));
}
export function messageTable(log: FlightLog, limit=150): void {
  const q=input('message-query').value.toUpperCase();
  const entries=log.messages.filter(item=>`${item.name} ${item.fields.join(' ')}`.toUpperCase().includes(q));
  table(el('message-table'),['Message','ID','Records','Instance field','Fields'],entries.slice(0,limit).map(item=>[
    item.name,String(item.id),String(item.count),item.instance_field??'—',item.fields.map(field=>item.units[field]?`${field} (${item.units[field]})`:field).join(', '),
  ]),entries.length,'No matching message definitions.',()=>messageTable(log,limit+150));
}
