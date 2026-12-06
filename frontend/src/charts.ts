import { init, use, type EChartsType } from 'echarts/core';
import { LineChart } from 'echarts/charts';
import { DataZoomComponent, GridComponent, LegendComponent, MarkLineComponent, TitleComponent, TooltipComponent } from 'echarts/components';
import { CanvasRenderer } from 'echarts/renderers';
import { elapsed, fixes, scopeRows, type Flight, type FlightEvent, type FlightLog, type Series } from './model';

use([LineChart,DataZoomComponent,GridComponent,LegendComponent,MarkLineComponent,TitleComponent,TooltipComponent,CanvasRenderer]);

export interface ChartOption { key: string; label: string; units: string; series: Series; columns: number[]; names: string[]; stepped?: boolean }
export function chartOptions(log: FlightLog): ChartOption[] {
  const result: ChartOption[] = [];
  const push = (key: string, label: string, units: string, series: Series | undefined, columns: number[], names = [label], stepped = false) => {
    if (series && series.rows.some(row => columns.some(column => row[column] != null))) {
      result.push({key,label,units,series,columns,names,stepped});
    }
  };
  const primary = log.metadata.primary_track;
  const track = primary ? log.tracks[primary] : undefined;
  push('alt-home','Altitude above home','m',track,[4]);
  push('alt-msl','Altitude MSL','m',track,[3]);
  push('agl','Altitude above terrain (logged)','m',log.series.terrain,[1]);
  push('speed','Ground speed','m/s',log.series.speed,[1]);
  push('climb','Vertical speed','m/s',log.series.speed,[2]);
  push('attitude','Attitude','°',log.series.attitude,[1,2,3],['Roll','Pitch','Yaw']);
  for (const key of Object.keys(log.series)) {
    const [type, instance] = key.split(':');
    const suffix = Number(instance) + 1;
    const series = log.series[key];
    if (type === 'battery') {
      for (const [i,[name,unit]] of [['Voltage','V'],['Current','A'],['Consumed capacity','mAh'],['Consumed energy','Wh']].entries())
        push(`${key}:${i}`,`Battery ${suffix} · ${name}`,unit,series,[i+1]);
    }
    if (type === 'gnss') {
      push(`${key}:fix`,`GNSS ${suffix} · Fix`,'',series,[1],undefined,true);
      push(`${key}:sats`,`GNSS ${suffix} · Satellites`,'',series,[2],undefined,true);
      push(`${key}:hdop`,`GNSS ${suffix} · HDOP`,'',series,[3]);
    }
    if (type === 'accuracy') {
      for (const [i,[name,unit]] of [['Horizontal accuracy','m'],['Vertical accuracy','m'],['Speed accuracy','m/s'],['VDOP','']].entries())
        push(`${key}:${i}`,`GNSS ${suffix} · ${name}`,unit,series,[i+1]);
    }
  }
  return result;
}

export class Charts {
  private chart: EChartsType;
  private cursor = document.createElement('span');
  private time = 0;

  constructor(private root: HTMLElement, seek: (time: number) => void) {
    this.chart=init(root);
    this.cursor.className='chart-cursor';
    root.append(this.cursor);
    this.chart.getZr().on('click',event=>{
      const pixel=[event.offsetX,event.offsetY];
      if (!this.chart.containPixel('grid',pixel)) return;
      const time=this.chart.convertFromPixel({xAxisIndex:0},event.offsetX);
      if (typeof time === 'number') seek(time);
    });
    this.chart.on('datazoom',()=>this.position(this.time));
    new ResizeObserver(()=>{ if (root.clientWidth) { this.chart.resize();this.position(this.time); } }).observe(root);
  }

  draw(option: ChartOption | undefined, window: Flight, events: FlightEvent[], light: boolean): void {
    this.chart.resize();
    this.chart.clear();
    if (!option) {
      this.chart.setOption({title:{text:'No graph data available',left:'center',top:'middle',textStyle:{color:light?'#475e71':'#9caec0',fontWeight:500,fontSize:14}}});
      this.cursor.hidden=true;
      return;
    }
    const rows=scopeRows(option.series.rows,window);
    const muted=light?'#475e71':'#9caec0', grid=light?'#c0ceda':'#2a3b4c';
    const isFix=option.key.endsWith(':fix');
    const track=option.key.startsWith('alt-');
    const lines=option.columns.map((column,index)=>{
      const data:(number|null)[][]=[];
      for (let i=0; i<rows.length; i++) {
        const row=rows[i], last=rows[i-1];
        if (last && ((track && row[6]!==last[6]) || (!track && Number(row[0])-Number(last[0])>5))) {
          data.push([(Number(row[0])+Number(last[0]))/2,null]);
        }
        data.push([row[0],row[column]]);
      }
      return {
        name:option.names[index],type:'line',data,showSymbol:false,connectNulls:false,
        step:option.stepped?'end':false, lineStyle:{width:1.6},
        markLine:index === 0 ? {symbol:'none',silent:true,label:{show:false},
          lineStyle:{type:'dashed',color:light?'#a05716':'#d89657',opacity:.56},
          data:events.filter(item=>item.severity!=='info'||['take-off','landing'].includes(item.type)).slice(0,250).map(item=>({xAxis:item.time_s}))} : undefined,
      };
    });
    this.chart.setOption({
      animation:false,color:light?['#007c69','#2a69bc','#9c4a09']:['#6de4c6','#83b4ff','#fbc77c'],
      textStyle:{color:muted},
      grid:{left:75,right:24,top:option.names.length>1?31:22,bottom:52},
      legend:{show:option.names.length>1,top:2,textStyle:{color:muted}},
      tooltip:{trigger:'axis',confine:true,axisPointer:{type:'line'},valueFormatter:(value:number|null)=> value == null ? '—' : isFix ? fixes[value]??String(value) : `${value.toFixed(2)} ${option.units}`},
      xAxis:{type:'value',min:window.start_s,max:Math.max(window.start_s+.001,window.end_s),axisLabel:{formatter:elapsed},axisLine:{lineStyle:{color:grid}},splitLine:{lineStyle:{color:grid}}},
      yAxis:{type:'value',scale:!isFix, min:isFix?0:undefined,max:isFix?8:undefined,interval:isFix?1:undefined,
        name:option.units,nameTextStyle:{color:muted},axisLabel:{formatter:isFix?(value:number)=>fixes[value]??String(value):undefined},splitLine:{lineStyle:{color:grid}}},
      dataZoom:[{type:'inside',filterMode:'none',zoomOnMouseWheel:true,moveOnMouseMove:true},{type:'slider',bottom:7,height:18,filterMode:'none',textStyle:{color:muted}}],
      series:lines,
    });
    this.position(this.time);
  }

  position(time: number): void {
    this.time=time;
    const pixel=this.chart.convertToPixel({xAxisIndex:0},time);
    this.cursor.hidden=typeof pixel!=='number'||!Number.isFinite(pixel)||pixel<74||pixel>this.root.clientWidth-23;
    if (!this.cursor.hidden) this.cursor.style.left=`${pixel}px`;
  }
}
