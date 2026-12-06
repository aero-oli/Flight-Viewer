import {
  BillboardCollection, BoundingSphere, Cartesian2, Cartesian3, Cartographic, CesiumTerrainProvider,
  CesiumWidget, Color, EllipsoidTerrainProvider, GeometryInstance, GridImageryProvider, GroundPolylineGeometry,
  GroundPolylinePrimitive, HeadingPitchRange, ImageryLayer,
  LabelCollection, LabelStyle, Math as CesiumMath, Material, Matrix4, PolylineCollection, Rectangle,
  PerspectiveFrustum, PolylineMaterialAppearance, SceneMode, ScreenSpaceEventHandler, ScreenSpaceEventType, UrlTemplateImageryProvider, VerticalOrigin,
} from 'cesium';
import 'cesium/Build/Cesium/Widgets/widgets.css';
import type { Point, Preferences } from './model';
import type { Route, SceneData } from './route';

const headingPitch = new HeadingPitchRange(0, -0.56, 0);
const coordinates = (point: Point, ground = false) => Cartesian3.fromDegrees(point[2], point[1], ground ? 0 : point[5] ?? 0);
const color = (value: string) => Color.fromCssColorString(value);

function glyph(fill: string, kind: 'plane' | 'direction' | 'pin'): HTMLCanvasElement {
  const canvas = document.createElement('canvas');
  canvas.width = canvas.height = 40;
  const ctx = canvas.getContext('2d')!;
  ctx.fillStyle = fill;
  ctx.strokeStyle = '#111c26';
  ctx.lineWidth = 3;
  ctx.lineJoin = 'round';
  ctx.beginPath();
  if (kind === 'pin') ctx.arc(20,20,10,0,Math.PI*2);
  else {
    ctx.moveTo(20, kind === 'plane' ? 3 : 11);
    ctx.lineTo(kind === 'plane' ? 35 : 32,kind === 'plane' ? 34 : 28);
    ctx.lineTo(20,kind === 'plane' ? 28 : 22);
    ctx.lineTo(kind === 'plane' ? 5 : 8,kind === 'plane' ? 34 : 28);
    ctx.closePath();
  }
  ctx.fill();
  ctx.stroke();
  return canvas;
}

export class Globe {
  readonly kind = 'cesium';
  private widget: CesiumWidget;
  private routes: PolylineCollection;
  private pins: BillboardCollection;
  private labels: LabelCollection;
  private aircraft: BillboardCollection;
  private arrows: BillboardCollection;
  private handler: ScreenSpaceEventHandler;
  private state?: SceneData;
  private mapKey = '';
  private terrainKey = '';
  private is3d = false;
  private terrainVersion = 0;
  private fitted = true;
  private projected?: GroundPolylinePrimitive;

  constructor(root: HTMLElement, private seek: (time: number) => void, private notify: (message: string) => void) {
    this.widget = new CesiumWidget(root, {
      sceneMode:SceneMode.SCENE2D, baseLayer:false, terrainProvider:new EllipsoidTerrainProvider(),
      skyBox:false, skyAtmosphere:false, shadows:false, useBrowserRecommendedResolution:true,
      requestRenderMode:true, maximumRenderTimeChange:Infinity,
    });
    const scene = this.widget.scene;
    scene.globe.showGroundAtmosphere = false;
    scene.globe.preloadAncestors = false;
    scene.globe.preloadSiblings = false;
    scene.screenSpaceCameraController.minimumZoomDistance = 8;
    scene.screenSpaceCameraController.maximumZoomDistance = 35_000_000;
    if (scene.sun) scene.sun.show = false;
    if (scene.moon) scene.moon.show = false;
    this.routes = scene.primitives.add(new PolylineCollection());
    this.pins = scene.primitives.add(new BillboardCollection());
    this.arrows = scene.primitives.add(new BillboardCollection());
    this.labels = scene.primitives.add(new LabelCollection());
    this.aircraft = scene.primitives.add(new BillboardCollection());
    this.aircraft.add({image:glyph('#f8ffff','plane'),scale:.82,show:false, position:Cartesian3.ZERO,
      disableDepthTestDistance:Infinity, alignedAxis:Cartesian3.UNIT_Z});
    new ResizeObserver(() => {
      if (this.fitted && this.state?.points.length) {
        this.widget.resize();
        this.fit();
      }
    }).observe(root);
    for (const event of ['pointerdown','wheel','touchstart']) {
      scene.canvas.addEventListener(event, () => { this.fitted = false; }, {passive:true});
    }
    this.handler = new ScreenSpaceEventHandler(scene.canvas);
    this.handler.setInputAction((event: {position:Cartesian2}) => {
      const picked = scene.pick(event.position);
      if (typeof picked?.id === 'number') this.seek(picked.id);
    }, ScreenSpaceEventType.LEFT_CLICK);
  }

  private line(route: Route[], width: number): void {
    let run: Cartesian3[] = [], lastColour = '', previous: Point | undefined;
    const flush = () => {
      if (run.length > 1) this.routes.add({positions:run,width,
        material:Material.fromType('Color',{color:color(lastColour)})});
    };
    for (const edge of route) {
      const shade = edge.colour;
      if (shade !== lastColour || edge.a !== previous) {
        flush(); run = [coordinates(edge.a)]; lastColour = shade;
      }
      run.push(coordinates(edge.b));
      previous = edge.b;
    }
    flush();
  }

  update(data: SceneData, preferences: Preferences): void {
    this.state = data;
    const scene = this.widget.scene;
    scene.backgroundColor = color(data.light ? '#dfe9ef' : '#0e1925');
    scene.globe.baseColor = color(data.light ? '#e6edf2' : '#162533');
    this.routes.removeAll();
    this.pins.removeAll();
    this.arrows.removeAll();
    this.labels.removeAll();
    if (this.projected) {
      scene.groundPrimitives.remove(this.projected);
      this.projected = undefined;
    }
    if (this.is3d && data.projection && GroundPolylinePrimitive.isSupported(scene)) {
      const lines: Cartesian3[][] = [];
      let last: Point | undefined;
      for (const edge of data.edges) {
        if (last !== edge.a) lines.push([coordinates(edge.a,true)]);
        lines.at(-1)!.push(coordinates(edge.b,true));
        last = edge.b;
      }
      if (lines.length) this.projected = scene.groundPrimitives.add(new GroundPolylinePrimitive({
        geometryInstances:lines.map(positions=>new GeometryInstance({geometry:new GroundPolylineGeometry({positions,width:2})})),
        appearance:new PolylineMaterialAppearance({material:Material.fromType('Color',{color:color(data.light?'#3c5267':'#90a5b9')})}),
        allowPicking:false,
      }));
    }
    this.line(data.raw,1.6);
    this.line(data.edges,3.5);
    if (data.points.length === 1) this.pins.add({image:glyph('#71d8bf','pin'),position:coordinates(data.points[0]),scale:.65});
    const arrow = glyph('#f3fbfd','direction');
    for (const direction of data.directions) this.arrows.add({image:arrow, position:coordinates(direction.point),
      scale:.55, rotation:-direction.angle, alignedAxis:Cartesian3.UNIT_Z,disableDepthTestDistance:Infinity});
    const images = new Map<string,HTMLCanvasElement>();
    for (const marker of data.markers) {
      if (!images.has(marker.colour)) images.set(marker.colour,glyph(marker.colour,'pin'));
      const ground = marker.point[5] == null;
      const position = coordinates(marker.point,ground);
      this.pins.add({image:images.get(marker.colour),position,scale:marker.time == null ? .88 : .53,
        id:marker.time,disableDepthTestDistance:Infinity});
      if (marker.time == null && marker.label) this.labels.add({position,text:marker.label,font:'600 12px sans-serif',
        style:LabelStyle.FILL_AND_OUTLINE,fillColor:Color.WHITE,outlineColor:Color.BLACK,outlineWidth:3.5,
        verticalOrigin:VerticalOrigin.BOTTOM,pixelOffset:new Cartesian2(0,-9),disableDepthTestDistance:Infinity});
    }
    const key = `${data.layer}:${data.light}`;
    if (key !== this.mapKey) {
      this.mapKey = key;
      scene.imageryLayers.removeAll(true);
      const grid = new GridImageryProvider({cells:8,color:color(data.light?'#9fb1be':'#496078'),
        glowColor:Color.TRANSPARENT,backgroundColor:color(data.light?'#dce8ef':'#152635')});
      scene.imageryLayers.add(new ImageryLayer(grid));
      if (data.layer !== 'grid') {
        const remote = data.layer === 'online';
        const provider = new UrlTemplateImageryProvider({
          url:`${preferences.tiles}/${data.layer}/{z}/{x}/{y}.png`,maximumLevel:remote?19:22,
        });
        provider.errorEvent.addEventListener(() => this.notify(remote ? 'Online street tiles are unavailable. The grid is still visible.' : 'Local imagery has missing tiles in this area.'));
        scene.imageryLayers.add(new ImageryLayer(provider));
      }
    }
    const terrainKey = data.terrain ? preferences.tiles : '';
    if (this.terrainKey !== terrainKey) {
      this.terrainKey = terrainKey;
      const version = ++this.terrainVersion;
      if (terrainKey) {
        void CesiumTerrainProvider.fromUrl(`${terrainKey}/terrain/`).then(provider => {
          if (version === this.terrainVersion) {
            scene.terrainProvider = provider;
            scene.requestRender();
          }
        }).catch(() => {
          if (version === this.terrainVersion) this.notify('Local terrain could not be loaded.');
        });
      } else scene.terrainProvider = new EllipsoidTerrainProvider();
    }
    scene.requestRender();
  }

  position(point: Point | undefined, yaw: number | undefined): void {
    const aircraft = this.aircraft.get(0);
    aircraft.show = point != null;
    if (point) {
      aircraft.position = coordinates(point);
      aircraft.rotation = yaw == null ? 0 : -yaw;
    }
    this.widget.scene.requestRender();
  }

  mode(value: boolean, preferences: Preferences): void {
    if (this.is3d === value) return;
    this.is3d = value;
    if (value) this.widget.scene.morphTo3D(0);
    else this.widget.scene.morphTo2D(0);
    if (this.state) this.update(this.state,preferences);
    this.fit();
  }

  fit(): void {
    this.fitted = true;
    const points = this.state?.points;
    if (!points?.length) return;
    const scene = this.widget.scene;
    const positions = points.map(point => coordinates(point));
    if (this.is3d) {
      const sphere = BoundingSphere.fromPoints(positions);
      const frustum = scene.camera.frustum;
      const vertical = (frustum instanceof PerspectiveFrustum ? frustum.fovy : undefined) ?? Math.PI/3;
      const horizontal = 2*Math.atan(Math.tan(vertical/2)*scene.canvas.clientWidth/Math.max(1,scene.canvas.clientHeight));
      headingPitch.range = Math.max(100,sphere.radius/Math.sin(Math.min(vertical,horizontal)/2)*1.34);
      scene.camera.viewBoundingSphere(sphere,headingPitch);
      // Release the target transform so ordinary globe controls continue to work.
      scene.camera.lookAtTransform(Matrix4.IDENTITY);
    } else {
      const rec = Rectangle.fromCartesianArray(positions);
      const centre = Rectangle.center(rec,new Cartographic());
      const pad = CesiumMath.toRadians(.00045);
      const halfWidth = Math.max(pad, Rectangle.computeWidth(rec)*.67);
      const halfHeight = Math.max(pad, Rectangle.computeHeight(rec)*.67);
      const rect = new Rectangle(CesiumMath.negativePiToPi(centre.longitude-halfWidth),
        Math.max(-Math.PI/2,centre.latitude-halfHeight),CesiumMath.negativePiToPi(centre.longitude+halfWidth),
        Math.min(Math.PI/2,centre.latitude+halfHeight));
      scene.camera.setView({destination:rect});
    }
    scene.requestRender();
  }

  destroy(): void { this.handler.destroy(); this.widget.destroy(); }
}
