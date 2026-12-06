import { wrapLongitude, type Point } from './model';
import type { SceneData } from './route';

export class Plan {
  readonly kind = 'plan';
  private canvas = document.createElement('canvas');
  private state?: SceneData;
  private aircraft?: Point;
  private yaw?: number;
  private scale = 1;
  private offset = [0,0];
  private origin = [0,0];
  private centre = [0,0];
  private drag?: { x: number; y: number; moved: boolean };
  private hits: {x:number;y:number;time:number}[] = [];

  constructor(root: HTMLElement, seek: (time: number) => void) {
    root.replaceChildren(this.canvas);
    this.canvas.ariaLabel = 'Flight trajectory, 2D fallback';
    this.canvas.tabIndex = 0;
    new ResizeObserver(() => this.draw()).observe(root);
    this.canvas.addEventListener('pointerdown',event => {
      this.canvas.setPointerCapture(event.pointerId);
      this.drag = {x:event.offsetX,y:event.offsetY,moved:false};
    });
    this.canvas.addEventListener('pointermove',event => {
      if (!this.drag) return;
      this.offset[0] += event.offsetX-this.drag.x;
      this.offset[1] += event.offsetY-this.drag.y;
      this.drag = {x:event.offsetX,y:event.offsetY,moved:true};
      this.draw();
    });
    this.canvas.addEventListener('pointerup',event => {
      if (this.drag && !this.drag.moved) {
        const hit = this.hits.find(item => Math.hypot(item.x-event.offsetX,item.y-event.offsetY) < 8);
        if (hit) seek(hit.time);
      }
      this.drag = undefined;
    });
    this.canvas.addEventListener('pointercancel',() => { this.drag = undefined; });
    this.canvas.addEventListener('wheel',event => {
      event.preventDefault();
      this.zoom(event.deltaY > 0 ? 0.85 : 1.18,event.offsetX,event.offsetY);
    },{passive:false});
    this.canvas.addEventListener('keydown',event => {
      if (event.key === '+' || event.key === '=') this.zoom(1.18);
      else if (event.key === '-') this.zoom(.85);
    });
  }

  private zoom(factor: number, x=this.canvas.clientWidth/2, y=this.canvas.clientHeight/2): void {
    this.offset[0] += (x-this.canvas.clientWidth/2-this.offset[0])*(1-factor);
    this.offset[1] += (y-this.canvas.clientHeight/2-this.offset[1])*(1-factor);
    this.scale *= factor;
    this.draw();
  }
  private project(point: Point): [number,number] {
    const cosine = Math.cos(this.origin[0]*Math.PI/180);
    return [wrapLongitude(point[2]-this.origin[1])*cosine,-(point[1]-this.origin[0])];
  }
  private screen(point: Point): [number,number] {
    const [x,y] = this.project(point);
    return [(x-this.centre[0])*this.scale + this.canvas.clientWidth/2 + this.offset[0],
      (y-this.centre[1])*this.scale + this.canvas.clientHeight/2 + this.offset[1]];
  }
  update(data: SceneData): void { this.state=data; this.draw(); }
  position(point: Point | undefined, yaw: number | undefined): void { this.aircraft=point; this.yaw=yaw; this.draw(); }
  mode(): void { /* No WebGL mode in the plan fallback. */ }

  fit(): void {
    const points = this.state?.points;
    if (points?.length) {
      this.origin = [points[0][1],points[0][2]];
      let minX=Infinity, minY=Infinity, maxX=-Infinity, maxY=-Infinity;
      for (const point of points) {
        const [x,y]=this.project(point);
        minX=Math.min(minX,x); minY=Math.min(minY,y); maxX=Math.max(maxX,x);maxY=Math.max(maxY,y);
      }
      this.centre=[(minX+maxX)/2,(minY+maxY)/2];
      this.scale=Math.min(this.canvas.clientWidth*.76/Math.max(.0006,maxX-minX),this.canvas.clientHeight*.68/Math.max(.0006,maxY-minY));
      this.offset=[0,0];
    }
    this.draw();
  }
  private draw(): void {
    const ctx = this.canvas.getContext('2d');
    if (!ctx) return;
    const {clientWidth:w,clientHeight:h} = this.canvas;
    const dpr = devicePixelRatio || 1;
    if (this.canvas.width !== w*dpr || this.canvas.height !== h*dpr) {
      this.canvas.width=w*dpr; this.canvas.height=h*dpr;
    }
    ctx.setTransform(dpr,0,0,dpr,0,0); ctx.clearRect(0,0,w,h);
    ctx.font='12px system-ui'; ctx.lineJoin='round'; ctx.lineCap='round';
    const state = this.state;
    if (!state) return;
    for (const edge of [...state.raw,...state.edges]) {
      const a=this.screen(edge.a), b=this.screen(edge.b);
      ctx.beginPath();ctx.moveTo(...a);ctx.lineTo(...b);
      ctx.strokeStyle=edge.colour;ctx.lineWidth=edge.colour==='#8194a7'?1.6:3;ctx.stroke();
    }
    if (state.points.length === 1) {
      const [x,y] = this.screen(state.points[0]);
      ctx.beginPath();ctx.arc(x,y,4,0,Math.PI*2);ctx.fillStyle='#71d8bf';ctx.fill();
    }
    const arrow = (point: Point, angle: number, size: number) => {
      const [x,y]=this.screen(point);
      ctx.save();ctx.translate(x,y);ctx.rotate(angle);ctx.beginPath();
      ctx.moveTo(0,-size);ctx.lineTo(size*.65,size*.6);ctx.lineTo(0,size*.36);ctx.lineTo(-size*.65,size*.6);
      ctx.closePath();ctx.fillStyle='#f2fbff';ctx.strokeStyle='#132332';ctx.lineWidth=1.4;ctx.fill();ctx.stroke();ctx.restore();
    };
    for (const item of state.directions) arrow(item.point,item.angle,5);
    this.hits=[];
    for (const marker of state.markers) {
      const [x,y]=this.screen(marker.point);
      ctx.beginPath();ctx.arc(x,y,marker.time == null ? 5 : 3,0,Math.PI*2);ctx.fillStyle=marker.colour;ctx.fill();
      if (marker.time == null && marker.label) {
        ctx.fillStyle=state.light?'#162b39':'#e9f4ff';ctx.fillText(marker.label,x+8,y-5);
      } else if (marker.time != null) this.hits.push({x,y,time:marker.time});
    }
    if (this.aircraft) arrow(this.aircraft,this.yaw??0,10);
  }
}
