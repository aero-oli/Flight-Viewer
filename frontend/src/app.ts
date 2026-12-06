import './style.css';
import type { ChartOption, Charts } from './charts';
import type { Globe } from './cesium-map';
import { type Plan } from './plan-map';
import { after, at, categoryColour, currentMode, elapsed, fixes, heading, latest, metric, scopeRows, utcLabel,
  type Bridge, type Flight, type FlightEvent, type FlightLog, type Point, type Preferences } from './model';
import { colourRoute, directions, edges, markers, scale } from './route';
import { button, el, eventTable, input, inspect, messageTable, node, pairs, parameterTable, select, setOptions } from './views';

let api: Bridge | undefined;
let prefs: Preferences = {version:'',tiles:'',online:false,theme:'dark',rail:'320',speed:'1',maps:{},attributions:{}};
let log: FlightLog | undefined;
let flight: Flight | undefined;
let flightIndex=-1;
let points: Point[]=[];
let events: FlightEvent[]=[];
let globe: Globe | Plan | undefined;
let mapPromise: Promise<Globe | Plan> | undefined;
let chart: Charts | undefined;
let chartOptions: ChartOption[]=[];
let time=0, playing=false, priorTick=0, frame=0;
let jobID=-1, phase='', analysedID=-1;
let tab='';
let is3d=false;
let lastReadout='';
let exportMessage='';
let active = false;

const status=(message:string,error=false)=>{
  el('status').textContent=message;el('status').dataset.error=String(error);
};
const mapAlert=(message:string)=>{
  const element=el('map-alert');element.textContent=message;element.hidden=!message;
};
const available=(value:boolean)=>{ el('map-tools').hidden=!value;el('map-footer').hidden=!value; };

async function ensureMap(): Promise<Globe | Plan> {
  mapPromise ??= (async()=>{
    const root=el('map');
    try {
      const {Globe}=await import('./cesium-map');
      return new Globe(root,seek,mapAlert);
    } catch (error) {
      console.warn('WebGL unavailable; using 2D plan',error);
      root.replaceChildren();
      const {Plan}=await import('./plan-map');
      return new Plan(root,seek);
    }
  })();
  globe=await mapPromise;
  button('map-3d').disabled=globe.kind==='plan';
  el('map').dataset.renderer=globe.kind;
  return globe;
}

function setLegend(option: ReturnType<typeof colourRoute>['legend']): void {
  const legend=el('legend');
  const head=node('div',option.title);head.className='legend-head';
  const body=node('div');body.className='legend-categories';
  for (const [label,colour] of option.categories??[]) {
    const item=node('span'),swatch=node('i');swatch.className='swatch';swatch.style.backgroundColor=colour;
    item.append(swatch,label);body.append(item);
  }
  legend.replaceChildren(head);
  if (option.min!=null) {
    const gradient=node('i');gradient.className='legend-bar';gradient.style.background=`linear-gradient(90deg,${scale.join(',')})`;
    const bounds=node('div');bounds.className='legend-head';bounds.append(node('span',option.min),node('span',option.max));
    legend.append(gradient,bounds);
  }
  legend.append(body);
}
function showMap(fit=false): void {
  if (!globe || !log || !flight) return;
  const route=colourRoute(log,flight,points,select('colour').value);
  const raw: ReturnType<typeof edges>=[];
  if(input('raw').checked) for (const [key,series] of Object.entries(log.tracks)) {
    if (key.startsWith('GPS ')&&key!==log.metadata.primary_track) raw.push(...edges(scopeRows(series.rows,flight) as Point[],'#8194a7'));
  }
  const layer=select('base-layer').value;
  mapAlert(globe.kind==='plan'?'2D plan fallback · WebGL is unavailable':!points.length?'No geographic positions in this interval.':'');
  globe.update({points,edges:route.edges,raw,markers:markers(flight,points,events,input('markers').checked),
    directions:input('directions').checked?directions(route.edges):[],projection:input('projection').checked,
    layer,terrain:input('terrain').checked&&prefs.maps.terrain,light:prefs.theme==='light'},prefs);
  const layerName=layer==='online'?'© OpenStreetMap contributors':layer==='grid'?'Geographic grid':prefs.attributions[layer]||`Local ${layer} imagery`;
  const alt=is3d?' · EGM96 to WGS84 ellipsoid':'';
  const terrain=input('terrain').checked&&prefs.maps.terrain&&globe.kind==='cesium'? ` · ${prefs.attributions.terrain||'Local terrain'}` : '';
  const current=globe.kind==='plan'?'Geographic plan':layerName;
  el('map-source').textContent=`${log.metadata.primary_track ?? 'No position'} · ${current}${alt}${terrain}`;
  setLegend(route.legend);
  if(fit) globe.fit();
  renderTime();
}

function selection(value: number): void {
  if(!log) return;
  flightIndex=value;
  flight=value<0?log.overview:log.flights[value];
  if (!flight) return;
  const key=log.metadata.primary_track;
  points=key?scopeRows(log.tracks[key].rows,flight) as Point[]:[];
  events=log.events.filter(event=>flight!.start_s<=event.time_s&&event.time_s<=flight!.end_s);
  inspect(log,flight);
  setOptions(select('event-type'),[['','All'],...[...new Set(events.map(event=>event.type))].sort().map(type=>[type,type] as [string,string])]);
  pause();
  const scrub=input('scrub');
  scrub.min=String(flight.start_s);scrub.max=String(Math.max(flight.start_s+.001,flight.end_s));
  scrub.disabled=flight.end_s<=flight.start_s;
  button('play').disabled=scrub.disabled;
  renderTimeline();
  seek(flight.start_s);
  showMap(true);
  void showPanel();
}

function renderTimeline(): void {
  if (!flight) return;
  const span=flight.end_s-flight.start_s;
  const segments=el('mode-segments'), ticks=el('event-ticks');
  segments.replaceChildren();ticks.replaceChildren();
  const labels=el('time-labels');labels.replaceChildren(node('span',elapsed(flight.start_s)),node('span',elapsed(flight.end_s)));
  if (!span) return;
  const fraction=(value:number)=>100*(value-flight!.start_s)/span;
  for (const mode of flight.modes) {
    const width=100*(mode.end_s-mode.start_s)/span;
    const segment=node('span',width>=7?mode.mode:'');segment.style.left=`${fraction(mode.start_s)}%`;
    segment.style.width=`${width}%`;segment.style.backgroundColor=categoryColour(mode.mode);
    segment.title=`${mode.mode} · ${elapsed(mode.start_s)} to ${elapsed(mode.end_s)}`;
    segments.append(segment);
  }
  const seen = new Map<number,FlightEvent>();
  for (const event of events) {
    if (event.severity==='info'&&!['arming','take-off','landing','EKF'].includes(event.type)) continue;
    const position=fraction(event.time_s), bucket=Math.round(position*2);
    const existing=seen.get(bucket);
    if (!existing || (event.severity==='error'&&existing.severity!=='error')) seen.set(bucket,event);
  }
  for (const event of seen.values()) {
    const tick=node('button');tick.style.left=`${fraction(event.time_s)}%`;
    tick.dataset.severity=event.severity;tick.title=`${elapsed(event.time_s)} · ${event.description}`;
    tick.setAttribute('aria-label',tick.title);tick.onclick=()=>seek(event.time_s);ticks.append(tick);
  }
}

function seek(value: number): void {
  if (!flight) return;
  time=Math.max(flight.start_s,Math.min(flight.end_s,value));
  input('scrub').value=String(time);
  input('scrub').setAttribute('aria-valuetext',elapsed(time));
  renderTime();
}
function renderTime(): void {
  if (!flight||!log) return;
  const mode=currentMode(flight,time), source=log.series;
  const point=at(points,time);
  const velocity=latest(source.speed?.rows,time);
  const battery=latest(source[`battery:${Object.keys(flight.battery)[0]}`]?.rows,time);
  const gps=latest(source[`gnss:${flight.primary_gnss}`]?.rows,time);
  const attitude=latest(source.attitude?.rows,time,1);
  const angular=attitude?.[3];
  const ix=after(points,time);
  const a=points[ix-1], b=points[ix];
  const yaw=angular!=null ? angular*Math.PI/180 : a && b && a[6]===b[6] ? heading(a,b) : undefined;
  globe?.position(point,yaw);
  chart?.position(time);
  const readout=`${elapsed(time)} / ${elapsed(flight.end_s)}`;
  const live:[string,string][]=[
    ['Above home',metric(point?.[4],'m')],['Ground speed',metric(velocity?.[1],'m/s')],
    ['Vertical speed',metric(velocity?.[2],'m/s')],['Voltage',metric(battery?.[1],'V',2)],
    ['Heading',yaw==null?'—':metric((yaw*180/Math.PI+360)%360,'°',0)],['Current',metric(battery?.[2],'A')],['GNSS fix',gps?.[1]==null?'—':fixes[gps[1]]??String(gps[1])],
  ];
  const stamp=JSON.stringify([readout,mode,live]);
  if (stamp===lastReadout) return;
  lastReadout=stamp;
  el('time-readout').textContent=readout;
  el('absolute-time').textContent=utcLabel(log.metadata.start_utc,time);
  el('mode-pill').textContent=mode;
  pairs(el('live'),live);
}
function pause():void {
  playing=false;cancelAnimationFrame(frame);
  button('play').textContent='▶';button('play').ariaLabel='Play';
}
function tick(now:number):void {
  if (!playing||!flight) return;
  if(priorTick) seek(time+Math.min(.1,(now-priorTick)/1000)*Number(select('speed').value));
  priorTick=now;
  if(time>=flight.end_s) pause();
  else frame=requestAnimationFrame(tick);
}
function play():void {
  if(!flight||flight.end_s<=flight.start_s) return;
  if(playing) {pause();return;}
  if(time>=flight.end_s)seek(flight.start_s);
  playing=true;priorTick=0;button('play').textContent='Ⅱ';button('play').ariaLabel='Pause';
  frame=requestAnimationFrame(tick);
}
button('play').onclick=play;
input('scrub').oninput=()=>seek(Number(input('scrub').value));

async function showPanel():Promise<void> {
  if(!log||!flight) return;
  const currentLog=log;
  el('analysis').hidden=!tab;
  for(const name of ['graphs','events','parameters','messages']){
    el(`${name}-panel`).hidden=tab!==name;
    document.querySelector(`[data-tab="${name}"]`)?.setAttribute('aria-expanded',String(tab===name));
  }
  if(tab==='graphs'){
    const module=await import('./charts');
    if(tab!=='graphs'||!flight||log!==currentLog) return;
    chart??=new module.Charts(el('chart'),seek);
    chartOptions=module.chartOptions(log);
    setOptions(select('graph-metric'),chartOptions.map(option=>[option.key,option.label]));
    drawChart();
  } else if(tab==='events') eventTable(events,seek,log.metadata.start_utc);
  else if(tab==='parameters') parameterTable(log);
  else if(tab==='messages') messageTable(log);
}
function drawChart():void {
  if(flight&&tab==='graphs') chart?.draw(chartOptions.find(option=>option.key===select('graph-metric').value),flight,events,prefs.theme==='light');
}
for(const item of document.querySelectorAll<HTMLButtonElement>('[data-tab]')){
  item.onclick=()=>{tab=tab===item.dataset.tab?'':item.dataset.tab??'';void showPanel();};
}
select('graph-metric').onchange=drawChart;
for(const id of ['event-query','severity','event-type'])el(id).addEventListener('input',()=>{if(log)eventTable(events,seek,log.metadata.start_utc);});
input('parameter-query').oninput=()=>{if(log)parameterTable(log);};
input('message-query').oninput=()=>{if(log)messageTable(log);};

async function present(data:FlightLog):Promise<void>{
  await ensureMap();
  log=data;
  lastReadout='';
  el('file-name').textContent=data.metadata.filename;el('file-name').title=data.metadata.filename;
  el('welcome').hidden=true;el('empty-inspector').hidden=true;el('flight-detail').hidden=false;
  available(true);button('export').disabled=false;
  for(const option of document.querySelectorAll<HTMLButtonElement>('[data-tab]'))option.disabled=false;
  setOptions(select('flight'),[['-1','Complete log'],...data.flights.map((item,index):[string,string]=>[String(index),item.label])],'-1');
  setOptions(select('csv-series'),[['trajectory','Trajectory'],['all','All series (long form)'],
    ...Object.entries(data.series).filter(([,series])=>series.rows.length).map(([key,series]):[string,string]=>[key,series.label])],'trajectory');
  selection(-1);
  await api?.report_ready(true,globe?.kind??'plan');
}

async function poll():Promise<void>{
  if(!api) return;
  try {
    const update=await api.status();
    if(update.phase==='loading'){
      el('load').hidden=false;
      el('load-label').textContent=`Analysing ${update.name}`;
      el<HTMLProgressElement>('progress').value=update.fraction;
    }else{
      el('load').hidden=true;
      if(update.phase==='ready'&&update.id!==analysedID){
        const data=await api.data(update.id);
        if(data){analysedID=update.id;await present(data);status(`${metric(data.metadata.records,'',0)} records · analysed in ${metric(update.analysis_s,'s',3)}`);}
      }else if(update.id!==jobID||update.phase!==phase){
        if(update.phase==='error')status(update.error,true);
        else if(update.phase==='cancelled')status('Analysis cancelled');
      }
    }
    if(update.id!==jobID&&update.phase==='loading') {pause();status('Reading DataFlash messages…');}
    jobID=update.id;phase=update.phase;
    const result=await api.export_state();
    if(result.message&&result.message!==exportMessage) status(result.message,result.phase==='error');
    if(result.phase!=='working') exportMessage=result.message;
  }catch(error){status(error instanceof Error?error.message:'The desktop connection failed.',true);}
  finally{window.setTimeout(()=>void poll(),phase==='loading'?110:380);}
}
async function pick():Promise<void>{
  if(api) await api.choose();
  else status('Open the desktop application to select a local log.',true);
}
button('open').onclick=()=>void pick();
button('welcome-open').onclick=()=>void pick();
button('cancel').onclick=()=>void api?.cancel();
select('flight').onchange=()=>selection(Number(select('flight').value));
select('colour').onchange=()=>showMap();
select('base-layer').onchange=()=>showMap();
for(const id of ['raw','projection','markers','directions','terrain'])input(id).onchange=()=>showMap();
button('fit').onclick=()=>globe?.fit();
button('layers').onclick=()=>{
  const options=el('layer-options');options.hidden=!options.hidden;button('layers').ariaExpanded=String(!options.hidden);
};
function mapMode(three:boolean):void{
  if(!globe||globe.kind!=='cesium')return;
  is3d=three;globe.mode(three,prefs);
  button('map-2d').ariaPressed=String(!three);button('map-3d').ariaPressed=String(three);
  showMap();
}
button('map-2d').onclick=()=>mapMode(false);button('map-3d').onclick=()=>mapMode(true);

function preferences(value:Preferences):void{
  prefs=value;document.documentElement.dataset.theme=prefs.theme;select('theme').value=prefs.theme;
  el('workspace').style.setProperty('--rail',`${prefs.rail}px`);
  select('speed').value=prefs.speed;
  input('online').checked=prefs.online;el('privacy').replaceChildren(node('i'),prefs.online?'Online maps enabled':'Offline');
  el('version').textContent=prefs.version?`v${prefs.version}`:'';
  el('terrain-option').hidden=!prefs.maps.terrain;
  const layers:[string,string][]=[['grid','Grid']];
  if(prefs.maps.street)layers.push(['street','Local street']);
  if(prefs.maps.satellite)layers.push(['satellite','Local satellite']);
  if(prefs.online)layers.push(['online','OpenStreetMap']);
  setOptions(select('base-layer'),layers);
}
async function changePreference(key:string,value:string|boolean):Promise<void>{
  try{
    if(api)preferences(await api.set_preference(key,value));
    else if(key==='theme')preferences({...prefs,theme:value==='light'?'light':'dark'});
  }catch{status('The preference could not be saved.',true);}
}
select('theme').onchange=async()=>{await changePreference('theme',select('theme').value);showMap();drawChart();};
select('speed').onchange=()=>void changePreference('speed',select('speed').value);
input('online').onchange=async()=>{await changePreference('online',input('online').checked);showMap();};
function localMaps():void{
  const maps=el('local-maps');maps.replaceChildren();
  for(const [layer,label] of [['street','Street imagery'],['satellite','Satellite imagery'],['terrain','Terrain']]){
    const row=node('div');row.className='local-row';
    const pick=node('button',prefs.maps[layer]?'Change folder':'Choose folder'), clear=node('button','Clear');
    pick.disabled=!api;clear.disabled=!api||!prefs.maps[layer];
    const credit=node('input');credit.type='text';credit.placeholder='Attribution for '+label.toLowerCase();
    credit.ariaLabel=credit.placeholder;credit.maxLength=160;credit.value=prefs.attributions[layer]??'';credit.disabled=!api;
    credit.onchange=async()=>{await changePreference(`${layer}_credit`,credit.value);showMap();};
    pick.onclick=async()=>{
      const updated=await api?.choose_map(layer);
      if(updated?.error){status(updated.error,true);return;}
      if(updated){preferences(updated);localMaps();showMap();}
    };
    clear.onclick=async()=>{const updated=await api?.clear_map(layer);if(updated){preferences(updated);localMaps();showMap();}};
    row.append(node('span',label),pick,clear,credit);maps.append(row);
  }
}
button('settings').onclick=()=>{localMaps();el<HTMLDialogElement>('settings-dialog').showModal();};
button('export').onclick=()=>el<HTMLDialogElement>('export-dialog').showModal();
select('export-format').onchange=()=>{el('csv-picker').hidden=select('export-format').value!=='csv';};
button('export-confirm').onclick=()=>{
  el<HTMLDialogElement>('export-dialog').close();
  exportMessage='';void api?.save(select('export-format').value,flightIndex,select('csv-series').value);
};
button('collapse').onclick=()=>{
  const collapsed=el('workspace').classList.toggle('collapsed');
  button('collapse').textContent=collapsed?'Show':'Hide';button('collapse').ariaExpanded=String(!collapsed);
};
const splitter=el('rail-split');
let railWidth=320;
const changeRail=(width:number)=>{railWidth=Math.round(Math.max(260,Math.min(520,width)));el('workspace').style.setProperty('--rail',`${railWidth}px`);};
splitter.onpointerdown=event=>splitter.setPointerCapture(event.pointerId);
splitter.onpointermove=event=>{if(splitter.hasPointerCapture(event.pointerId))changeRail(window.innerWidth-event.clientX);};
splitter.onpointerup=()=>void changePreference('rail',String(railWidth));
splitter.onkeydown=event=>{
  if(event.key==='ArrowLeft'||event.key==='ArrowRight'){event.preventDefault();changeRail(Number(prefs.rail)+(event.key==='ArrowLeft'?10:-10));void changePreference('rail',String(railWidth));}
};
document.addEventListener('keydown',event=>{
  if((event.ctrlKey||event.metaKey)&&event.key.toLowerCase()==='o'){event.preventDefault();void pick();return;}
  if((event.target as HTMLElement).closest('input, button, select, dialog, summary, canvas'))return;
  if(event.code==='Space'&&flight){event.preventDefault();play();}
  if(event.key.toLowerCase()==='f')globe?.fit();
  if(event.key==='ArrowLeft'||event.key==='ArrowRight')seek(time+(event.key==='ArrowLeft'?-1:1)*(event.shiftKey?10:1));
});
window.addEventListener('dragover',event=>{event.preventDefault();document.body.classList.add('dragging');});
window.addEventListener('dragleave',event=>{if(!event.relatedTarget)document.body.classList.remove('dragging');});
window.addEventListener('drop',event=>{event.preventDefault();document.body.classList.remove('dragging');});
async function connect():Promise<void>{
  if(active||!window.pywebview?.api)return;
  active=true;api=window.pywebview.api;
  try{preferences(await api.preferences());}catch{status('Preferences are unavailable.',true);}
  void poll();
}
window.addEventListener('pywebviewready',()=>void connect());
void connect();
